// rivr - C/C++ front end (x86 vector and x87 instructions of assembler text:
// MMX to AVX2, FMA, AES, SHA and BMI; Intel SDM volume 2)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "asm_text.h"

namespace rivr_c {

namespace {

// opcode map (1 0F, 2 0F 38, 3 0F 3A), then the prefix (none, 66, F3, F2) or that the name's suffix
// ps, pd, ss or sd gives it (SCALAR), without ss and sd (PACKED)
enum Map : u8 { O = 1,
                S = 2,
                A = 3,
                P66 = 4,
                PF3 = 8,
                PF2 = 12,
                PACKED = 16,
                SCALAR = 32 };

// what an operand is: a vector of the instruction's width, at most xmm, xmm, mm, a general register
// whose width sets W, one of any width, one of 32 or of 64 bits, none (E + n: the opcode extension n)
enum Class : u8 { V,
                  H,
                  X,
                  M,
                  G,
                  D,
                  L,
                  Q,
                  E };

enum : u16 {
  N = 1,          // VEX: a further source
  NS = 2,         // only ss and sd have it
  MM = 4,         // also on MMX registers, without the prefix
  IMM = 8,        // an immediate first
  W1 = 16,        // REX.W or VEX.W
  XM = 32,        // not on ymm
  YM = 64,        // only on ymm
  LEG = 128,      // without a VEX form
  VEX = 256,      // only VEX, the name with a v
  BARE = 512,     // only VEX, the name without
  ST = 1024,      // the ModRM operand is the destination
  MEM = 2048,     // the ModRM operand is memory
  REG = 4096,     // a register
  XMM0 = 8192,    // %xmm0 first, or left out
  FIRST = 16384,  // a source comes first: BARE the further one, else one that the immediate names
  SFX = 32768     // the name may end in the size of the general registers
};

// instructions of consecutive opcodes, a dot for each that is another's
struct Group {
  const char* names;
  u8 opc, map, reg, rm;
  u16 fl;
};

const Group groups[] = {
    {"add mul . . sub min div max", 0x58, O | SCALAR, V, V, N},
    {"sqrt", 0x51, O | SCALAR, V, V, NS},
    {"rsqrtps rcpps", 0x52, O, V, V, 0},
    {"rsqrtss rcpss", 0x52, O | PF3, X, X, N},
    {"and andn or xor", 0x54, O | PACKED, V, V, N},
    {"unpckl unpckh", 0x14, O | PACKED, V, V, N},
    {"cmp", 0xC2, O | SCALAR, V, V, N | IMM},
    {"shuf", 0xC6, O | PACKED, V, V, N | IMM},
    {"mova", 0x28, O | PACKED, V, V, 0},
    {"mova", 0x29, O | PACKED, V, V, ST | MEM},
    {"movu", 0x10, O | PACKED, V, V, 0},
    {"movu", 0x11, O | PACKED, V, V, ST | MEM},
    {"movl", 0x12, O | PACKED, X, X, N | MEM},
    {"movl", 0x13, O | PACKED, X, X, ST | MEM},
    {"movh", 0x16, O | PACKED, X, X, N | MEM},
    {"movh", 0x17, O | PACKED, X, X, ST | MEM},
    {"movhlps", 0x12, O, X, X, N | REG},
    {"movlhps", 0x16, O, X, X, N | REG},
    {"movnt", 0x2B, O | PACKED, V, V, ST | MEM},
    {"movmsk", 0x50, O | PACKED, D, V, REG},
    {"ucomiss comiss", 0x2E, O, X, X, 0},
    {"ucomisd comisd", 0x2E, O | P66, X, X, 0},
    {"movss", 0x10, O | PF3, X, X, MEM},
    {"movss", 0x10, O | PF3, X, X, REG | N},
    {"movss", 0x11, O | PF3, X, X, ST | MEM},
    {"movsd", 0x10, O | PF2, X, X, MEM},
    {"movsd", 0x10, O | PF2, X, X, REG | N},
    {"movsd", 0x11, O | PF2, X, X, ST | MEM},
    {"movsldup", 0x12, O | PF3, V, V, 0},
    {"movshdup", 0x16, O | PF3, V, V, 0},
    {"movddup", 0x12, O | PF2, V, V, 0},
    {"haddpd hsubpd", 0x7C, O | P66, V, V, N},
    {"haddps hsubps", 0x7C, O | PF2, V, V, N},
    {"addsubpd", 0xD0, O | P66, V, V, N},
    {"addsubps", 0xD0, O | PF2, V, V, N},
    {"cvtps2pd", 0x5A, O, V, H, 0},
    {"cvtpd2ps", 0x5A, O | P66, H, V, 0},
    {"cvtss2sd", 0x5A, O | PF3, X, X, N},
    {"cvtsd2ss", 0x5A, O | PF2, X, X, N},
    {"cvtdq2ps", 0x5B, O, V, V, 0},
    {"cvtps2dq", 0x5B, O | P66, V, V, 0},
    {"cvttps2dq", 0x5B, O | PF3, V, V, 0},
    {"cvttpd2dq", 0xE6, O | P66, H, V, 0},
    {"cvtdq2pd", 0xE6, O | PF3, V, H, 0},
    {"cvtpd2dq", 0xE6, O | PF2, H, V, 0},
    {"cvtsi2ss", 0x2A, O | PF3, X, G, N | SFX},
    {"cvtsi2sd", 0x2A, O | PF2, X, G, N | SFX},
    {"cvttss2si cvtss2si", 0x2C, O | PF3, G, X, SFX},
    {"cvttsd2si cvtsd2si", 0x2C, O | PF2, G, X, SFX},
    {"cvtpi2ps", 0x2A, O, X, M, LEG},
    {"cvtpi2pd", 0x2A, O | P66, X, M, LEG},
    {"cvttps2pi cvtps2pi", 0x2C, O, M, X, LEG},
    {"cvttpd2pi cvtpd2pi", 0x2C, O | P66, M, X, LEG},
    {"movd", 0x6E, O | P66, V, G, MM | XM},
    {"movd", 0x7E, O | P66, V, G, MM | XM | ST},
    {"movq", 0x7E, O | PF3, X, X, 0},
    {"movq", 0xD6, O | P66, X, X, ST | MEM},
    {"movq", 0x6F, O, M, M, LEG},
    {"movq", 0x7F, O, M, M, LEG | ST | MEM},
    {"movq", 0x6E, O | P66, V, Q, MM | XM | W1 | REG},
    {"movq", 0x7E, O | P66, V, Q, MM | XM | W1 | REG | ST},
    {"movdqa", 0x6F, O | P66, V, V, 0},
    {"movdqa", 0x7F, O | P66, V, V, ST | MEM},
    {"movdqu", 0x6F, O | PF3, V, V, 0},
    {"movdqu", 0x7F, O | PF3, V, V, ST | MEM},
    {"lddqu", 0xF0, O | PF2, V, V, MEM},
    {"movntdq", 0xE7, O | P66, V, V, ST | MEM},
    {"movntq", 0xE7, O, M, M, LEG | ST | MEM},
    {"movnti", 0xC3, O, G, G, LEG | ST | MEM | SFX},
    {"movntdqa", 0x2A, S | P66, V, V, MEM},
    {"maskmovdqu", 0xF7, O | P66, X, X, REG},
    {"maskmovq", 0xF7, O, M, M, LEG | REG},
    {"movq2dq", 0xD6, O | PF3, X, M, LEG | REG},
    {"movdq2q", 0xD6, O | PF2, M, X, LEG | REG},
    {"pmovmskb", 0xD7, O | P66, D, V, MM | REG},
    {"punpcklbw punpcklwd punpckldq packsswb pcmpgtb pcmpgtw pcmpgtd packuswb punpckhbw punpckhwd punpckhdq packssdw",
     0x60, O | P66, V, V, N | MM},
    {"punpcklqdq punpckhqdq", 0x6C, O | P66, V, V, N},
    {"pcmpeqb pcmpeqw pcmpeqd", 0x74, O | P66, V, V, N | MM},
    {"paddq pmullw . . psubusb psubusw pminub pand paddusb paddusw pmaxub pandn pavgb . . pavgw pmulhuw pmulhw . . "
     "psubsb psubsw pminsw por paddsb paddsw pmaxsw pxor",
     0xD4, O | P66, V, V, N | MM},
    {"pmuludq pmaddwd psadbw . psubb psubw psubd psubq paddb paddw paddd", 0xF4, O | P66, V, V, N | MM},
    {"psrlw psrld psrlq", 0xD1, O | P66, V, H, N | MM},
    {"psraw psrad", 0xE1, O | P66, V, H, N | MM},
    {"psllw pslld psllq", 0xF1, O | P66, V, H, N | MM},
    {"psrlw psrld psrlq", 0x71, O | P66, E + 2, V, IMM | MM | REG},
    {"psraw psrad", 0x71, O | P66, E + 4, V, IMM | MM | REG},
    {"psllw pslld psllq", 0x71, O | P66, E + 6, V, IMM | MM | REG},
    {"psrldq", 0x73, O | P66, E + 3, V, IMM | REG},
    {"pslldq", 0x73, O | P66, E + 7, V, IMM | REG},
    {"pshufd", 0x70, O | P66, V, V, IMM},
    {"pshufhw", 0x70, O | PF3, V, V, IMM},
    {"pshuflw", 0x70, O | PF2, V, V, IMM},
    {"pshufw", 0x70, O, M, M, LEG | IMM},
    {"pinsrw", 0xC4, O | P66, V, D, N | IMM | MM | XM},
    {"pextrw", 0xC5, O | P66, D, V, IMM | MM | XM | REG},
    // SSSE3 and SSE4
    {"pshufb phaddw phaddd phaddsw pmaddubsw phsubw phsubd phsubsw psignb psignw psignd pmulhrsw", 0x00, S | P66, V, V, N | MM},
    {"pabsb pabsw pabsd", 0x1C, S | P66, V, V, MM},
    {"palignr", 0x0F, A | P66, V, V, N | IMM | MM},
    {"pblendvb . . . blendvps blendvpd", 0x10, S | P66, V, V, LEG | XMM0},
    {"ptest", 0x17, S | P66, V, V, 0},
    {"pmovsxbw pmovsxbd pmovsxbq pmovsxwd pmovsxwq pmovsxdq", 0x20, S | P66, V, H, 0},
    {"pmovzxbw pmovzxbd pmovzxbq pmovzxwd pmovzxwq pmovzxdq", 0x30, S | P66, V, H, 0},
    {"pmuldq pcmpeqq . packusdw", 0x28, S | P66, V, V, N},
    {"pcmpgtq pminsb pminsd pminuw pminud pmaxsb pmaxsd pmaxuw pmaxud pmulld", 0x37, S | P66, V, V, N},
    {"phminposuw", 0x41, S | P66, X, X, 0},
    {"roundps roundpd", 0x08, A | P66, V, V, IMM},
    {"roundss roundsd", 0x0A, A | P66, X, X, N | IMM},
    {"blendps blendpd pblendw", 0x0C, A | P66, V, V, N | IMM},
    {"pextrb pextrw", 0x14, A | P66, X, D, IMM | ST},
    {"pextrd", 0x16, A | P66, X, L, IMM | ST},
    {"pextrq", 0x16, A | P66, X, Q, IMM | ST | W1},
    {"extractps", 0x17, A | P66, X, D, IMM | ST},
    {"pinsrb", 0x20, A | P66, X, D, N | IMM},
    {"insertps", 0x21, A | P66, X, X, N | IMM},
    {"pinsrd", 0x22, A | P66, X, L, N | IMM},
    {"pinsrq", 0x22, A | P66, X, Q, N | IMM | W1},
    {"dpps", 0x40, A | P66, V, V, N | IMM},
    {"dppd", 0x41, A | P66, X, X, N | IMM},
    {"mpsadbw . pclmulqdq", 0x42, A | P66, V, V, N | IMM},
    {"pcmpestrm pcmpestri pcmpistrm pcmpistri", 0x60, A | P66, X, X, IMM},
    // AES and SHA
    {"aesimc", 0xDB, S | P66, X, X, 0},
    {"aesenc aesenclast aesdec aesdeclast", 0xDC, S | P66, V, V, N},
    {"aeskeygenassist", 0xDF, A | P66, X, X, IMM},
    {"sha1nexte sha1msg1 sha1msg2 . sha256msg1 sha256msg2", 0xC8, S, X, X, LEG},
    {"sha256rnds2", 0xCB, S, X, X, LEG | XMM0},
    {"sha1rnds4", 0xCC, A, X, X, LEG | IMM},
    // AVX, AVX2 and F16C
    {"broadcastss", 0x18, S | P66, V, H, VEX},
    {"broadcastsd", 0x19, S | P66, V, H, VEX | YM},
    {"broadcastf128", 0x1A, S | P66, V, H, VEX | YM | MEM},
    {"maskmovps maskmovpd", 0x2C, S | P66, V, V, VEX | N | MEM},
    {"maskmovps maskmovpd", 0x2E, S | P66, V, V, VEX | N | MEM | ST},
    {"permilps permilpd", 0x0C, S | P66, V, V, VEX | N},
    {"permilps permilpd", 0x04, A | P66, V, V, VEX | IMM},
    {"testps testpd", 0x0E, S | P66, V, V, VEX},
    {"perm2f128", 0x06, A | P66, V, V, VEX | YM | N | IMM},
    {"insertf128", 0x18, A | P66, V, H, VEX | YM | N | IMM},
    {"extractf128", 0x19, A | P66, V, H, VEX | YM | IMM | ST},
    {"cvtph2ps", 0x13, S | P66, V, H, VEX},
    {"cvtps2ph", 0x1D, A | P66, V, H, VEX | IMM | ST},
    {"blendvps blendvpd pblendvb", 0x4A, A | P66, V, V, VEX | N | FIRST},
    {"pbroadcastb pbroadcastw", 0x78, S | P66, V, H, VEX},
    {"pbroadcastd pbroadcastq", 0x58, S | P66, V, H, VEX},
    {"broadcasti128", 0x5A, S | P66, V, H, VEX | YM | MEM},
    {"permps", 0x16, S | P66, V, V, VEX | YM | N},
    {"permd", 0x36, S | P66, V, V, VEX | YM | N},
    {"permq permpd", 0x00, A | P66, V, V, VEX | YM | IMM | W1},
    {"pblendd", 0x02, A | P66, V, V, VEX | N | IMM},
    {"perm2i128", 0x46, A | P66, V, V, VEX | YM | N | IMM},
    {"inserti128", 0x38, A | P66, V, H, VEX | YM | N | IMM},
    {"extracti128", 0x39, A | P66, V, H, VEX | YM | IMM | ST},
    {"psrlvd psravd psllvd", 0x45, S | P66, V, V, VEX | N},
    {"psrlvq . psllvq", 0x45, S | P66, V, V, VEX | N | W1},
    {"pmaskmovd", 0x8C, S | P66, V, V, VEX | N | MEM},
    {"pmaskmovq", 0x8C, S | P66, V, V, VEX | N | MEM | W1},
    {"pmaskmovd", 0x8E, S | P66, V, V, VEX | N | MEM | ST},
    {"pmaskmovq", 0x8E, S | P66, V, V, VEX | N | MEM | ST | W1},
    {"fmaddsub fmsubadd fmadd . fmsub . fnmadd . fnmsub", 0x96, S | SCALAR, V, V, VEX | N},
    // BMI1, BMI2 and ADX
    {"andn", 0xF2, S, G, G, BARE | N | SFX},
    {"blsr", 0xF3, S, E + 1, G, BARE | SFX},
    {"blsmsk", 0xF3, S, E + 2, G, BARE | SFX},
    {"blsi", 0xF3, S, E + 3, G, BARE | SFX},
    {"bzhi . bextr", 0xF5, S, G, G, BARE | N | FIRST | SFX},
    {"pext", 0xF5, S | PF3, G, G, BARE | N | SFX},
    {"pdep mulx", 0xF5, S | PF2, G, G, BARE | N | SFX},
    {"sarx", 0xF7, S | PF3, G, G, BARE | N | FIRST | SFX},
    {"shlx", 0xF7, S | P66, G, G, BARE | N | FIRST | SFX},
    {"shrx", 0xF7, S | PF2, G, G, BARE | N | FIRST | SFX},
    {"rorx", 0xF0, A | PF2, G, G, BARE | IMM | SFX},
    {"adcx", 0xF6, S | P66, G, G, LEG | SFX},
    {"adox", 0xF6, S | PF3, G, G, LEG | SFX},
};

const char* const suffixes[] = {"ps", "pd", "ss", "sd"};
// predicates of cmpps by their numbers, without AVX the first eight
const char* const predicates[] = {"eq", "lt", "le", "unord", "neq", "nlt", "nle", "ord",
                                  "eq_uq", "nge", "ngt", "false", "neq_oq", "ge", "gt", "true",
                                  "eq_os", "lt_oq", "le_oq", "unord_s", "neq_us", "nlt_uq", "nle_uq", "ord_s",
                                  "eq_us", "nge_uq", "ngt_uq", "false_os", "neq_os", "ge_oq", "gt_oq", "true_us"};
const char* const orders[] = {"132", "213", "231"};

}  // namespace

SseMatch asmSse(std::string_view mn, const Vec<X86Op>& ops, bool x64, SseCode& c) {
  const bool v = mn.size() > 1 && mn[0] == 'v';
  std::string_view name = v ? mn.substr(1) : mn, stem;
  auto ends = [](std::string_view s, std::string_view t) { return s.size() > t.size() && s.substr(s.size() - t.size()) == t; };
  u32 fp = 0, order = 0;
  i64 imm = -1;  // the name implies it
  for (u32 k = 0; k < countof(suffixes); k++)
    if (ends(name, suffixes[k]))
      fp = k, stem = name.substr(0, name.size() - 2);
  for (u32 k = 0; k < countof(orders); k++)
    if (ends(stem, orders[k]))
      order = k + 1, stem.remove_suffix(3);
  if (stem.substr(0, 3) == "cmp")
    for (u32 k = 0; k < (v ? countof(predicates) : 8); k++)
      if (stem.substr(3) == predicates[k])
        imm = k, stem = "cmp";
  // pclmulXqYqdq: the low or high half of each operand
  if (name.size() == 12 && name.substr(0, 6) == "pclmul" && name[7] == 'q' && ends(name, "qdq") &&
      (name[6] == 'l' || name[6] == 'h') && (name[8] == 'l' || name[8] == 'h'))
    imm = (name[6] == 'h') | (name[8] == 'h') << 4, name = "pclmulqdq";

  u32 w = 0;  // the instruction's width in bytes
  for (const X86Op& o : ops)
    if (o.k == X86Op::Vec && o.width > w)
      w = o.width;
  static const X86Op none;
  SseMatch found = SSE_UNKNOWN;
  auto matches = [&](const Group& g, u32 nth, char size) {
    const u32 fl = g.fl, need = w;
    const bool suffixed = g.map & (PACKED | SCALAR), fma = suffixed && (g.map & 3) == S, vexed = v || fl & BARE;
    if ((v ? fl & (LEG | BARE) : fl & VEX) || (suffixed && fp > 1 && (g.map & PACKED || (fma && nth < 2))) || fma != !!order)
      return false;
    found = SSE_OPERANDS;
    c = SseCode();
    u32 i = 0;
    if (imm >= 0 || fl & IMM) {
      if (!(fl & IMM) || (imm < 0 && (!ops.n || ops[0].k != X86Op::Imm || ops[0].imm < -128 || ops[0].imm > 255)))
        return false;
      c.imm = imm < 0 ? ops[i++].imm : imm;
      c.nimm = 1;
    }
    u32 bytes = w;
    if (g.reg == H && v) {  // to half the width: from memory only the name tells it
      if (!size && ops.n && ops[0].k == X86Op::Mem)
        return false;
      bytes = size == 'y' ? 32 : size ? 16
                                      : w;
    }
    if (need > bytes || (bytes == 8 && (v || !(fl & MM || g.reg == M || g.rm == M))) || (bytes < 32 && fl & YM) ||
        (bytes == 32 && (!v || fl & XM || (suffixed && fp > 1))))
      return false;

    auto take = [&] { return i < ops.n ? &ops[i++] : &none; };
    const X86Op *rm, *reg = nullptr, *more = nullptr, *mask = nullptr;
    if (fl & XMM0 && ops.n == 3) {
      if (ops[0].k != X86Op::Vec || ops[0].reg || ops[0].width != 16)
        return false;
      i++;
    }
    const bool further = vexed && (fl & N || (fl & NS && fp > 1));
    if (fl & FIRST)
      (v ? mask : more) = take();
    if (g.reg >= E) {
      rm = take();
      more = vexed ? take() : nullptr;
    } else {
      const X86Op* a = take();
      if (further && !more)
        more = take();
      const X86Op* b = take();
      rm = fl & ST ? b : a;
      reg = fl & ST ? a : b;
    }
    if (i != ops.n)
      return false;
    u32 gpr = size == 'q' ? 8 : size == 'l' ? 4
                                            : 0;
    auto is = [&](const X86Op& o, u8 cl) {
      if (cl < G)
        return o.k == X86Op::Vec && o.width == (cl == V ? bytes : cl == M             ? 8
                                                              : cl == X || bytes > 16 ? 16
                                                                                      : bytes);
      if (o.k != X86Op::Reg || o.width < (cl == Q ? 8u : 4u) || (cl == L && o.width != 4) || (cl == G && gpr && gpr != o.width))
        return false;
      gpr = cl == G ? o.width : gpr;
      return true;
    };
    if (rm->k == X86Op::Mem ? fl & REG || (g.rm == Q && !x64) : fl & MEM || !is(*rm, g.rm))
      return false;
    if ((reg && !is(*reg, g.reg)) || (more && !is(*more, fl & BARE ? G : g.reg == X ? X
                                                                                    : V)) ||
        (mask && !is(*mask, V)))
      return false;

    static const u8 prefixes[] = {0, 0x66, 0xF3, 0xF2};
    static const u32 maps[] = {0, 0x0F00, 0x0F3800, 0x0F3A00};
    c.legacy = prefixes[fma ? 1 : suffixed            ? fp
                              : bytes == 8 && fl & MM ? 0
                                                      : g.map >> 2 & 3];
    c.opc = maps[g.map & 3] | (g.opc + nth + (fma ? (order - 1) * 16 + (fp > 1) : 0));
    c.w = fl & W1 || gpr == 8 || (fma && fp & 1) ? 8 : 4;
    if (vexed)
      c.vex = (i32)((more ? more->reg : 0) | (bytes == 32 ? 16 : 0));
    if (mask)
      c.imm = mask->reg << 4, c.nimm = 1;
    c.rm = *rm;
    c.rm.k = rm->k == X86Op::Mem ? X86Op::Mem : X86Op::Reg;
    c.reg.reg = reg ? reg->reg : g.reg - E;
    return true;
  };

  for (const Group& g : groups) {
    const std::string_view list = g.names, want = g.map & (PACKED | SCALAR) ? stem : name;
    u32 nth = 0;
    for (size_t p = 0, e; p < list.size(); p = e + 1, nth++) {
      e = std::min(list.find(' ', p), list.size());
      const std::string_view n = list.substr(p, e - p);
      if (n == "." || want.substr(0, n.size()) != n)
        continue;
      const char size = want.size() == n.size() + 1 ? want.back() : 0;
      if (want.size() != n.size() && !(g.fl & SFX && (size == 'l' || (size == 'q' && x64))) &&
          !(g.reg == H && v && (size == 'x' || size == 'y')))
        continue;
      if (matches(g, nth, size))
        return SSE_FOUND;
    }
  }
  return found;
}

SseMatch asmX87(std::string_view mn, const Vec<X86Op>& ops, SseCode& c, bool& stack) {
  // by the opcode from D8 on, then the ModRM byte's reg field: with memory, with %st(i), and those
  // that are one ModRM byte each, from E0 on
  static const char* const memory[] = {
      "fadds fmuls fcoms fcomps fsubs fsubrs fdivs fdivrs",
      "flds . fsts fstps fldenv fldcw fnstenv fnstcw",
      "fiaddl fimull ficoml ficompl fisubl fisubrl fidivl fidivrl",
      "fildl fisttpl fistl fistpl . fldt . fstpt",
      "faddl fmull fcoml fcompl fsubl fsubrl fdivl fdivrl",
      "fldl fisttpll fstl fstpl frstor . fnsave fnstsw",
      "fiadds fimuls ficoms ficomps fisubs fisubrs fidivs fidivrs",
      "filds fisttps fists fistps fbld fildll fbstp fistpll"};
  static const char* const registers[] = {
      "fadd fmul fcom fcomp fsub fsubr fdiv fdivr",
      "fld fxch",
      "fcmovb fcmove fcmovbe fcmovu",
      "fcmovnb fcmovne fcmovnbe fcmovnu . fucomi fcomi",
      "fadd fmul . . fsub fsubr fdiv fdivr",
      "ffree . fst fstp fucom fucomp",
      "faddp fmulp . . fsubp fsubrp fdivp fdivrp",
      ". . . . . fucomip fcomip"};
  static const char* const alone[] = {
      "", ("fchs fabs . . ftst fxam . . fld1 fldl2t fldl2e fldpi fldlg2 fldln2 fldz . f2xm1 fyl2x fptan fpatan fxtract "
           "fprem1 fdecstp fincstp fprem fyl2xp1 fsqrt fsincos frndint fscale fsin fcos"),
      ". . . . . . . . . fucompp", ". . fnclex fninit"};
  SseMatch found = SSE_UNKNOWN;
  auto is = [&](std::string_view s) {
    auto code = [&](u32 opc, u32 field, X86Op::K k, u32 reg) {
      c = SseCode();
      c.opc = opc, c.reg.reg = field, c.rm.k = k, c.rm.reg = reg;
      return SSE_FOUND;
    };
    const u32 n = ops.n;
    const bool status = s == "fnstsw";
    stack = !status && s != "fldcw" && s != "fnstcw" && s != "fnclex";
    if (s == "fcompp" || s == "fnop")
      return n ? SSE_OPERANDS : code(s == "fnop" ? 0xD9 : 0xDE, s == "fnop" ? 2 : 3, X86Op::Reg, s != "fnop");
    for (u32 k = 0; k < countof(memory); k++) {
      if (i32 f = k < countof(alone) ? nthName(alone[k], s) : -1; f >= 0)
        return n ? SSE_OPERANDS : code(0xD8 + k, 4 + ((u32)f >> 3), X86Op::Reg, (u32)f & 7);
      if (i32 f = nthName(memory[k], s); f >= 0) {
        if (status && n == 1 && ops[0].k == X86Op::Reg && ops[0].width == 2 && !ops[0].reg)
          return code(0xDF, 4, X86Op::Reg, 0);
        if (n != 1 || ops[0].k != X86Op::Mem)
          return SSE_OPERANDS;
        code(0xD8 + k, (u32)f, X86Op::Mem, 0);
        c.rm = ops[0];
        return SSE_FOUND;
      }
      i32 f = nthName(registers[k], s);
      if (f < 0)
        continue;
      found = SSE_OPERANDS;
      // D8, DA, DB and DF name the top last, DC and DE first; fxch, comparisons and the
      // popping forms have %st(1) without an operand
      const bool first = k == 4 || k == 6, pair = k == 0 || k == 2 || k == 3 || k == 7 || first,
                 compare = (k == 0 && (f == 2 || f == 3)) || k == 7 || (k == 3 && f > 4);
      if (n > 2 || (n == 2 && !pair))
        continue;
      if (!n) {
        if (compare || k == 6 || (k == 1 && f == 1) || (k == 5 && f > 3))
          return code(0xD8 + k, (u32)f, X86Op::Reg, 1);
        continue;
      }
      const X86Op &top = ops[first ? 0 : n - 1], &o = ops[n == 2 && first ? 1 : 0];
      if (o.k == X86Op::St && (n == 1 ? !pair || compare || !k || k == 6 : top.k == X86Op::St && !top.reg))
        return code(0xD8 + k, (u32)f, X86Op::Reg, o.reg);
    }
    return found;
  };
  if (SseMatch m = is(mn))
    return m;
  // fstcw is fwait and fnstcw
  if (mn.size() < 5 || mn[0] != 'f' || nthName("finit fclex fstcw fstsw fstenv fsave", mn) < 0)
    return SSE_UNKNOWN;
  char name[8] = "fn";
  for (size_t k = 1; k < mn.size(); k++)
    name[k + 1] = mn[k];
  const SseMatch m = is(std::string_view(name, mn.size() + 1));
  c.legacy = 0x9B;
  return m;
}

}  // namespace rivr_c
