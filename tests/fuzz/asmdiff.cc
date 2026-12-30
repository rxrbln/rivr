// rivr - differential test of the C front end's inline assembler: random lines
// of GNU assembly, as C asm statements through rivr and through GNU as; where
// both accept a line its bytes must agree, a line only rivr accepts is an error
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

typedef std::string Str;
typedef std::vector<Str> Strs;

static uint64_t rs;
static unsigned below(unsigned n) {
  rs ^= rs << 13, rs ^= rs >> 7, rs ^= rs << 17;
  return (unsigned)(rs % n);
}
static bool chance(unsigned pct) { return below(100) < pct; }
static Str pick(const Strs& v) { return v[below((unsigned)v.size())]; }
static Strs words(const char* s) {
  Strs v;
  for (const char* p = s; *p;) {
    while (*p == ' ')
      p++;
    const char* q = p;
    while (*q && *q != ' ')
      q++;
    if (q > p)
      v.push_back(Str(p, q));
    p = q;
  }
  return v;
}
static Str cat(std::initializer_list<Str> parts) {
  Str s;
  for (const Str& p : parts)
    s += p;
  return s;
}

// x86 in AT&T syntax (x64: 64-bit mode)
static bool x64;
static Str xReg(unsigned w) {
  static const Strs r8 = words("al cl dl bl ah ch dh bh"), r8x = words("spl bpl sil dil r8b r9b r12b r15b"),
                    r16 = words("ax cx dx bx sp bp si di"), r32 = words("eax ecx edx ebx esp ebp esi edi"),
                    r64 = words("rax rcx rdx rbx rsp rbp rsi rdi r8 r9 r10 r11 r12 r13 r14 r15"),
                    rx = words("r8 r9 r10 r11 r12 r13 r14 r15");
  if (w == 8)
    return cat({"%", x64 && chance(30) ? pick(r8x) : pick(r8)});
  if (x64 && w != 64 && chance(25))
    return cat({"%", pick(rx), w == 16 ? "w" : "d"});
  return cat({"%", pick(w == 16 ? r16 : w == 32 ? r32
                                                : r64)});
}
static unsigned xWidth() {
  unsigned w = 8u << below(x64 ? 4 : 3);
  return w;
}
static Str num(int64_t v) {
  char b[32];
  if (chance(30) && v >= 0)
    snprintf(b, sizeof b, "0x%llx", (unsigned long long)v);
  else
    snprintf(b, sizeof b, "%lld", (long long)v);
  return b;
}
static int64_t xVal() {
  static const int64_t edge[] = {0, 1, 2, 31, 63, 127, 128, 255, 256, -1, -128, -129, 0x7fff, 0xffff,
                                 0x12345678, 0x7fffffff, 0x80000000LL, 0xffffffffLL, -0x80000000LL};
  if (chance(70))
    return edge[below(sizeof edge / sizeof *edge)];
  return chance(50) ? (int64_t)below(4096) : (int64_t)rs;
}
static Str xMem() {
  Str base = xReg(x64 && chance(85) ? 64 : 32), idx = xReg(base[1] == 'r' ? 64 : 32), s;
  if (idx == "%rsp" || idx == "%esp")
    idx = base[1] == 'r' ? "%rbx" : "%ebx";
  if (chance(60))
    s = num(chance(50) ? (int64_t)below(256) - 128 : xVal());
  if (chance(10))
    return s.empty() ? "0x1000" : s;
  if (chance(30))
    return cat({s, "(", chance(80) ? base : "", ",", idx, chance(70) ? cat({",", num(1 << below(4))}) : "", ")"});
  return cat({s, "(", base, ")"});
}
static Str xOp(unsigned w) {
  unsigned c = below(10);
  return c < 5 ? xReg(w) : c < 7 ? cat({"$", num(xVal())})
                                 : xMem();
}
static Str genX86op() {
  static const Strs zero = words("nop pause cpuid rdtsc rdtscp lfence mfence sfence ud2 hlt cli sti cld std syscall "
                                 "ret int3 leave cltd clc stc cmc cwtl cltq cqto retq retl"),
                    two = words("mov add sub and or xor xchg adc sbb cmp test xadd cmpxchg"), shift = words("rol ror shl shr sar sal"),
                    one = words("not neg inc dec bswap mul div push pop"), bit = words("bsf bsr popcnt lzcnt tzcnt imul lea"),
                    sfx = words("b w l q");
  unsigned c = below(10), w = xWidth();
  Str mn, sf = chance(40) ? (x64 ? pick(sfx) : pick(sfx).substr(0, 1)) : "";
  if (sf == "q" && !x64)
    sf = "l";
  if (c == 0)
    return pick(zero);
  if (c <= 4) {
    mn = pick(two);
    unsigned k = below(10);
    Str src = k < 4 ? xReg(w) : k < 7 ? cat({"$", num(xVal())})
                                      : xMem(),
        dst = k >= 7 || chance(60) ? xReg(w) : xOp(w);
    return cat({mn, sf, " ", src, ", ", dst});
  }
  if (c <= 6) {
    mn = pick(shift);
    Str dst = chance(70) ? xReg(w) : xMem();
    unsigned k = below(4);
    return k == 0 ? cat({mn, sf, " ", dst}) : cat({mn, sf, " ", k == 1 ? "%cl" : cat({"$", num(below(70))}), ", ", dst});
  }
  if (c <= 8) {
    mn = pick(one);
    return cat({mn, sf, " ", chance(80) ? xReg(w) : xMem()});
  }
  mn = pick(bit);
  if (mn == "imul" && chance(40))
    return cat({mn, sf, " $", num(xVal()), ", ", chance(80) ? xReg(w) : xMem(), ", ", xReg(w)});
  return cat({mn, sf, " ", chance(80) ? xReg(w) : xMem(), ", ", xReg(w)});
}
// vector instructions: operands of the form without and with a v, V a vector,
// W one or memory, H the same of at most xmm, S xmm, T xmm or memory, M mm, K memory,
// G a general register, R one or memory, Q one of 64 bits, I an immediate
struct VecOps {
  const char *names, *plain, *vex;
};
static const VecOps vecOps[] = {
    {"addps addpd subps subpd mulps mulpd divps divpd minps minpd maxps maxpd andps andpd andnps andnpd orps orpd xorps xorpd "
     "unpcklps unpcklpd unpckhps unpckhpd haddps haddpd hsubps hsubpd addsubps addsubpd cmpeqps cmpltpd cmpleps cmpunordpd "
     "cmpneqps cmpnltpd cmpnleps cmpordpd punpcklqdq punpckhqdq pmuldq pcmpeqq packusdw pcmpgtq pminsb pminsd pminuw pminud "
     "pmaxsb pmaxsd pmaxuw pmaxud pmulld aesenc aesenclast aesdec aesdeclast",
     "WV", "WVV"},
    {"punpcklbw punpcklwd punpckldq packsswb pcmpgtb pcmpgtw pcmpgtd packuswb punpckhbw punpckhwd punpckhdq packssdw pcmpeqb "
     "pcmpeqw pcmpeqd paddq pmullw psubusb psubusw pminub pand paddusb paddusw pmaxub pandn pavgb pavgw pmulhuw pmulhw psubsb "
     "psubsw pminsw por paddsb paddsw pmaxsw pxor pmuludq pmaddwd psadbw psubb psubw psubd psubq paddb paddw paddd pshufb "
     "phaddw phaddd phaddsw pmaddubsw phsubw phsubd phsubsw psignb psignw psignd pmulhrsw",
     "wv", "WVV"},
    {"addss addsd subss subsd mulss mulsd divss divsd minss minsd maxss maxsd sqrtss sqrtsd rsqrtss rcpss cvtss2sd cvtsd2ss "
     "cmpeqss cmpnlesd",
     "TS", "TSS"},
    {"pclmullqlqdq pclmulhqlqdq pclmullqhqdq pclmulhqhqdq", "TS", "TSS"},
    {"sqrtps sqrtpd rsqrtps rcpps movaps movapd movups movupd movdqa movdqu movsldup movshdup movddup cvtdq2ps cvtps2dq "
     "cvttps2dq ptest",
     "WV", "WV"},
    {"movaps movapd movups movupd movdqa movdqu movntps movntpd movntdq", "VK", "VK"},
    {"pabsb pabsw pabsd", "wv", "WV"},
    {"lddqu movntdqa", "KV", "KV"},
    {"ucomiss ucomisd comiss comisd aesimc phminposuw movq", "TS", "TS"},
    {"movlps movlpd movhps movhpd", "KS", "KSS"},
    {"movlps movlpd movhps movhpd movss movsd movq", "SK", "SK"},
    {"movhlps movlhps movss movsd", "SS", "SSS"},
    {"movss movsd", "KS", "KS"},
    {"shufps shufpd blendps blendpd pblendw dpps mpsadbw pclmulqdq cmpps cmppd", "IWV", "IWVV"},
    {"palignr", "Iwv", "IWVV"},
    {"roundps roundpd pshufd pshufhw pshuflw", "IWV", "IWV"},
    {"roundss roundsd dppd insertps cmpss cmpsd", "ITS", "ITSS"},
    {"pcmpestrm pcmpestri pcmpistrm pcmpistri aeskeygenassist", "ITS", "ITS"},
    {"pshufw", "IwM", ""},
    {"psrlw psrld psrlq psraw psrad psllw pslld psllq", "wv", "HVV"},
    {"psrlw psrld psrlq psraw psrad psllw pslld psllq", "Iv", "IVV"},
    {"psrldq pslldq", "IS", "IVV"},
    {"movmskps movmskpd", "SG", "VG"},
    {"pmovmskb", "vG", "VG"},
    {"cvtps2pd cvtdq2pd pmovsxbw pmovsxbd pmovsxbq pmovsxwd pmovsxwq pmovsxdq pmovzxbw pmovzxbd pmovzxbq pmovzxwd pmovzxwq "
     "pmovzxdq",
     "TS", "HV"},
    {"cvtpd2ps cvtpd2dq cvttpd2dq", "TS", "Vh"},
    {"cvtpd2psx cvtpd2dqy cvttpd2dqx", "", "WS"},
    {"cvtsi2ss cvtsi2sd cvtsi2ssl cvtsi2sdl cvtsi2ssq cvtsi2sdq", "RS", "RSS"},
    {"cvttss2si cvtss2si cvttsd2si cvtsd2si cvttss2sil cvtsd2siq", "TG", "TG"},
    {"cvtpi2ps cvtpi2pd", "wS", ""},
    {"cvtps2pi cvttps2pi cvtpd2pi cvttpd2pi", "TM", ""},
    {"movd movq", "Rv", "RS"},
    {"movd movq", "vR", "SR"},
    {"movq", "wM", ""},
    {"movq movntq", "MK", ""},
    {"movnti", "GK", ""},
    {"maskmovdqu movhlps", "SS", "SS"},
    {"maskmovq", "MM", ""},
    {"movq2dq", "MS", ""},
    {"movdq2q", "SM", ""},
    {"pinsrw", "IRv", "IRSS"},
    {"pextrw", "IvG", "ISG"},
    {"pinsrb pinsrd pinsrq", "IRS", "IRSS"},
    {"pextrb pextrw pextrd pextrq extractps", "ISR", "ISR"},
    {"pblendvb blendvps blendvpd sha256rnds2", "0TS", ""},
    {"pblendvb blendvps blendvpd sha1nexte sha1msg1 sha1msg2 sha256msg1 sha256msg2 sha256rnds2", "TS", ""},
    {"sha1rnds4", "ITS", ""},
    {"broadcastss broadcastsd pbroadcastb pbroadcastw pbroadcastd pbroadcastq", "", "HV"},
    {"broadcastf128 broadcasti128", "", "KY"},
    {"maskmovps maskmovpd pmaskmovd pmaskmovq", "", "KVV"},
    {"maskmovps maskmovpd pmaskmovd pmaskmovq", "", "VVK"},
    {"permilps permilpd psrlvd psravd psllvd psrlvq psllvq", "", "WVV"},
    {"permilps permilpd", "", "IWV"},
    {"testps testpd", "", "WV"},
    {"perm2f128 perm2i128", "", "IUYY"},
    {"permq permpd", "", "IUY"},
    {"permd permps", "", "UYY"},
    {"insertf128 inserti128", "", "ITYY"},
    {"extractf128 extracti128", "", "IYT"},
    {"cvtph2ps", "", "HV"},
    {"cvtps2ph", "", "IVH"},
    {"pblendd", "", "IWVV"},
    {"blendvps blendvpd pblendvb", "", "VWVV"},
    {"cmpeq_uqps cmpngepd cmpngtps cmpfalsepd cmpneq_oqps cmpgepd cmpgtps cmptruepd cmpeq_osps cmplt_oqpd cmple_oqps cmpunord_spd "
     "cmpneq_usps cmpnlt_uqpd cmpnle_uqps cmpord_spd cmpeq_usps cmpnge_uqpd cmpngt_uqps cmpfalse_ospd cmpneq_osps cmpge_oqpd "
     "cmpgt_oqps cmptrue_uspd",
     "", "WVV"},
    {"fmadd132ps fmadd213pd fmadd231ps fmsub132pd fmsub213ps fmsub231pd fnmadd132ps fnmadd213pd fnmadd231ps fnmsub132pd "
     "fnmsub213ps fnmsub231pd fmaddsub132ps fmaddsub213pd fmaddsub231ps fmsubadd132pd fmsubadd213ps fmsubadd231pd",
     "", "WVV"},
    {"fmadd132ss fmadd213sd fmadd231ss fmsub132sd fmsub213ss fnmadd231sd fnmsub132ss fnmsub231sd", "", "TSS"},
    {"zeroupper zeroall", "", "."},
    {"emms", ".", ""},
    {"andn andnl pdep pext mulx mulxq", "RGG", ""},
    {"bzhi bextr sarx shlx shrx shlxl sarxq", "GRG", ""},
    {"blsr blsmsk blsi blsrl adcx adox adcxl adoxq", "RG", ""},
    {"rorx rorxl", "IRG", ""},
    {"crc32b", "BG", ""},
    {"crc32l crc32q crc32", "RG", ""},
    {"crc32w movbe movbew", "2G", ""},
    {"movbe movbel", "KG", ""},
    {"movbe movbeq", "GK", ""},
};
static Str genX86vec() {
  const VecOps& o = vecOps[below(sizeof vecOps / sizeof *vecOps)];
  const bool v = !*o.plain || (*o.vex && chance(50));
  const unsigned wide = v ? below(2) : 1 + below(2), gpr = x64 && chance(50) ? 64 : 32;  // ymm, xmm, mm
  auto reg = [&](const char* kind, unsigned n) { return cat({"%", kind, std::to_string(below(n))}); };
  const unsigned xs = x64 ? 16 : 8;
  Str s = pick(words(o.names)), args;
  for (const char* p = v ? o.vex : o.plain; *p && *p != '.'; p++) {
    char k = *p;
    if (chance(3))
      k = "VWSTMKGRQIY"[below(11)];
    const bool mem = strchr("WwHTRUBh2", k) && chance(k == 'h' ? 0 : 30);
    const char* any = wide == 0 ? "ymm" : "xmm";
    Str a = mem || k == 'K'        ? xMem()
            : k == 'V' || k == 'W' ? reg(any, xs)
            : k == 'v' || k == 'w' ? wide == 2 ? reg("mm", 8) : reg("xmm", xs)
            : strchr("HhST", k) ? reg("xmm", xs)
            : k == 'Y' || k == 'U' ? reg("ymm", xs)
            : k == 'M'             ? reg("mm", 8)
            : k == '0'             ? Str("%xmm0")
            : k == 'B'             ? xReg(8)
            : k == '2'             ? xReg(chance(70) ? 16 : 32)
            : k == 'I'             ? cat({"$", num(below(chance(95) ? 256 : 512))})
                                   : xReg(chance(90) ? gpr : 32);
    args += cat({args.empty() ? " " : ", ", a});
  }
  return cat({v ? "v" : "", s, args});
}
static Str genX86() { return chance(50) ? genX86vec() : cat({chance(5) ? "lock " : "", genX86op()}); }

// AArch64: names, then operands. ~r a register of the line's width, ~x ~w of 64 and 32 bits, ~R ~X also sp,
// ~i<n> a constant below n (~j<n> from 1 to n), ~g a signed small one, ~l a logical one, ~c a condition, ~h lsl to asr;
// ~f a float of the line's size, ~H ~S ~D ~Q of theirs; after [sizes] ~v a vector of one of them, ~u its elements
// twice as long, ~U the same in 128 bits, ~t half as long in 64 or 128 bits, ~b bytes, ~q words, ~2 a 2 where it
// has 128 bits, ~e an element, ~E one of vectors 0-15, ~z ~y a scalar of the size and twice that, ~k a shift in range;
// ~m an address, ~n one with writing back, ~p for pairs, ~L a list of vectors
static const char* const a64Lines[] = {
    "add sub adds subs and orr eor ands bic orn eon bics adc sbcs udiv sdiv mul mneg lsl lsr asr ror lslv rorv ~r, ~r, ~r",
    "add sub adds subs and orr eor ands bic orn eon bics ~r, ~r, ~r, ~h #~i32",
    "and orr eor bics ror ~r, ~r, ~r, ror #~i32",
    "add sub ~R, ~R, #~i4096",
    "add sub ~R, ~R, #~i4096, lsl #12",
    "add sub adds subs ~r, ~r, #~g",
    "adds subs ~r, ~R, #~i4096",
    "cmp cmn ~R, #~i4096",
    "cmp cmn tst mvn neg negs ngc ngcs mov ~r, ~r",
    "cmp cmn tst mvn neg negs ~r, ~r, ~h #~i32",
    "add sub adds subs ~x, ~x, ~w, sxtw #~i5",
    "add sub adds subs ~x, ~X, ~w, uxtb #~i5",
    "add sub ~X, ~X, ~x, lsl #~i5",
    "add sub ~X, ~X, ~x",
    "add sub adds subs ~w, ~w, ~w, uxth #~i5",
    "cmp cmn ~x, ~w, sxth #~i5",
    "and orr eor ands bic ~r, ~r, #~l",
    "tst ~r, #~l",
    "mov ~r, #~l",
    "mov ~x, #~i70000",
    "mov ~r, #~g",
    "mov ~x, sp",
    "mov sp, ~x",
    "movz movn movk ~r, #~i65536",
    "movz movn movk ~r, #~i65536, lsl #16",
    "movz movn movk ~x, #~i65536, lsl #48",
    "lsl lsr asr ror ~r, ~r, #~i32",
    "extr ~r, ~r, ~r, #~i32",
    "ubfx sbfx bfxil bfi ubfiz sbfiz ~r, ~r, #~i16, #~j16",
    "ubfm sbfm bfm ~r, ~r, #~i32, #~i32",
    "bfc ~r, #~i16, #~j16",
    "sxtb sxth uxtb uxth ~w, ~w",
    "sxtb sxth sxtw ~x, ~w",
    "rbit rev rev16 clz cls ~r, ~r",
    "rev32 rev64 ~x, ~x",
    "madd msub ~r, ~r, ~r, ~r",
    "smaddl umaddl smsubl umsubl ~x, ~w, ~w, ~x",
    "smull umull smnegl umnegl ~x, ~w, ~w",
    "smulh umulh ~x, ~x, ~x",
    "crc32b crc32h crc32w crc32cb crc32ch crc32cw ~w, ~w, ~w",
    "crc32x crc32cx ~w, ~w, ~x",
    "csel csinc csinv csneg ~r, ~r, ~r, ~c",
    "cset csetm ~r, ~c",
    "cinc cinv cneg ~r, ~r, ~c",
    "ccmp ccmn ~r, ~r, #~i16, ~c",
    "ccmp ccmn ~r, #~i32, #~i16, ~c",
    "br blr ret ~x",
    "svc hvc smc brk hlt #~i65536",
    "hint #~i128",
    "bti c",
    "bti jc",
    "dc civac, ~x",
    "dc cvau, ~x",
    "dc zva, ~x",
    "dc isw, ~x",
    "ic ivau, ~x",
    "ic iallu",
    "ic ialluis",
    "paciasp",
    "autibsp",
    "eret",
    "msr daifset, #~i16",
    "msr daifclr, #~i16",
    "mrs ~x, s3_3_c4_c2_0",
    "msr s3_0_c1_c0_2, ~x",
    "mrs ~x, ttbr0_el1",
    "msr vbar_el1, ~x",
    "ldr str ~r, ~m",
    "ldr str ~r, ~n",
    "ldr str ~f, ~m",
    "ldr str ~Q, ~m",
    "ldr str ~Q, ~n",
    "ldr str ~B, ~m",
    "ldrb strb ldrh strh ldrsb ldrsh ~w, ~m",
    "ldrb strb ldrh strh ldrsb ldrsh ~w, ~n",
    "ldrsb ldrsh ldrsw ~x, ~m",
    "ldrsw ~x, ~n",
    "ldur stur ~r, [~X, #~g]",
    "ldurb sturh ldursb ~w, [~X, #~g]",
    "ldursw ~x, [~X, #~g]",
    "ldur stur ~f, [~X, #~g]",
    "prfm pldl1keep, ~m",
    "prfm pstl2strm, ~m",
    "prfm #~i32, [~X]",
    "prfum pldl3strm, [~X, #~g]",
    "ldp stp ~r, ~r, ~p",
    "ldp stp ~f, ~f, ~p",
    "ldp stp ~Q, ~Q, ~p",
    "ldnp stnp ~x, ~x, [~X, #16]",
    "ldpsw ~x, ~x, ~p",
    "ldxr ldaxr ldar stlr ldapr ~r, [~X]",
    "ldxrb ldaxrh ldarb stlrh ldaprb ~w, [~X]",
    "stxr stlxr ~w, ~r, [~X]",
    "stxrb stlxrh ~w, ~w, [~X]",
    "ldxp ldaxp ~r, ~r, [~X]",
    "stxp stlxp ~w, ~r, ~r, [~X]",
    "ldadd ldadda ldaddal ldaddl ldclr ldeoral ldset ldsmaxa ldsmin ldumaxl ldumin swp swpal cas casa casal ~r, ~r, [~X]",
    "ldaddb ldaddalh ldclrah ldeorlb swpb swpalh casb casalh ~w, ~w, [~X]",
    "stadd staddl stclr steorl stset stumax ~r, [~X]",
    "casp caspal x0, x1, x2, x3, [~X]",
    "caspa w4, w5, w20, w21, [~X]",
    "fadd fsub fmul fdiv fmax fmin fmaxnm fminnm fnmul ~f, ~f, ~f",
    "fmov fabs fneg fsqrt frintn frintp frintm frintz frinta frintx frinti ~f, ~f",
    "fmadd fmsub fnmadd fnmsub ~f, ~f, ~f, ~f",
    "fcmp fcmpe ~f, ~f",
    "fcmp fcmpe ~f, #0.0",
    "fccmp fccmpe ~f, ~f, #~i16, ~c",
    "fcsel ~f, ~f, ~f, ~c",
    "fcvt ~D, ~S",
    "fcvt ~S, ~D",
    "fcvt ~H, ~S",
    "fcvt ~D, ~H",
    "fcvt ~S, ~H",
    "fcvt ~H, ~D",
    "fcvtzs fcvtzu fcvtns fcvtnu fcvtas fcvtau fcvtps fcvtpu fcvtms fcvtmu ~r, ~f",
    "scvtf ucvtf ~f, ~r",
    "fcvtzs fcvtzu ~r, ~f, #~j32",
    "scvtf ucvtf ~f, ~r, #~j32",
    "fjcvtzs ~w, ~D",
    "fmov ~w, ~S",
    "fmov ~S, ~w",
    "fmov ~x, ~D",
    "fmov ~D, ~x",
    "fmov ~r, ~H",
    "fmov ~H, ~r",
    "fmov ~f, #0.5",
    "fmov ~f, #-3.25",
    "fmov ~f, #31",
    "[bhs]shadd srhadd shsub smax smin sabd saba uhadd urhadd uhsub umax umin uabd uaba mla mls mul smaxp uminp ~v, ~v, ~v",
    "[bhsd]sqadd sqsub cmgt cmge sshl sqshl srshl sqrshl add cmtst addp uqadd uqsub cmhi cmhs ushl uqshl urshl uqrshl sub cmeq ~v, ~v, ~v",
    "[bhsd]uzp1 trn1 zip1 uzp2 trn2 zip2 ~v, ~v, ~v",
    "[bhsd]sqadd sqsub sqshl sqrshl uqadd uqsub uqshl uqrshl ~z, ~z, ~z",
    "[d]cmgt cmge sshl srshl add cmtst cmhi cmhs ushl urshl sub cmeq ~z, ~z, ~z",
    "[hs]sqdmulh sqrdmulh sqrdmlah ~z, ~z, ~z",
    "[hs]sqdmulh sqrdmulh ~v, ~v, ~v",
    "[b]pmul and bic orr orn eor bsl bit bif ~v, ~v, ~v",
    "[b]rev16 cnt not mvn rbit mov ~v, ~v",
    "[bhs]rev64 cls clz ~v, ~v",
    "[bh]rev32 ~v, ~v",
    "[bhsd]abs neg suqadd usqadd sqabs sqneg ~v, ~v",
    "[bhsd]suqadd usqadd sqabs sqneg ~z, ~z",
    "[d]abs neg ~z, ~z",
    "[bhsd]cmgt cmeq cmlt cmge cmle ~v, ~v, #0",
    "[d]cmgt cmeq cmlt cmge cmle ~z, ~z, #0",
    "[bhs]saddlp sadalp uaddlp uadalp ~u, ~v",
    "[hsd]xtn~2 sqxtn~2 sqxtun~2 uqxtn~2 ~t, ~W",
    "[bhs]sqxtn sqxtun uqxtn ~z, ~y",
    "[b]shll~2 ~U, ~v, #8",
    "[h]shll~2 ~U, ~v, #16",
    "[s]shll~2 ~U, ~v, #32",
    "[bhs]saddl~2 ssubl~2 sabal~2 sabdl~2 uaddl~2 usubl~2 uabal~2 uabdl~2 smlal~2 smlsl~2 smull~2 umlal~2 umlsl~2 umull~2 ~U, ~v, ~v",
    "[hs]sqdmlal~2 sqdmlsl~2 sqdmull~2 ~U, ~v, ~v",
    "[hs]sqdmlal sqdmlsl sqdmull ~y, ~z, ~z",
    "[bhs]saddw~2 ssubw~2 uaddw~2 usubw~2 ~U, ~U, ~v",
    "[hsd]addhn~2 subhn~2 raddhn~2 rsubhn~2 ~t, ~W, ~W",
    "[b]pmull~2 ~U, ~v, ~v",
    "pmull v~i32.1q, v~i32.1d, v~i32.1d",
    "pmull2 v~i32.1q, v~i32.2d, v~i32.2d",
    "[sd]fmaxnm fmla fadd fmulx fcmeq fmax frecps fminnm fmls fsub fmin frsqrts fmaxnmp faddp fmul fcmge facge fmaxp fdiv fminnmp fabd fcmgt facgt fminp ~v, ~v, ~v",
    "[sd]fmulx fcmeq frecps frsqrts fcmge facge fabd fcmgt facgt ~z, ~z, ~z",
    "[sd]frintn frintm fcvtns fcvtms fcvtas scvtf fabs frintp frintz fcvtps fcvtzs frecpe frinta frintx fcvtnu fcvtmu fcvtau ucvtf fneg frinti fcvtpu fcvtzu frsqrte fsqrt ~v, ~v",
    "[sd]fcvtns fcvtms fcvtas scvtf fcvtps fcvtzs frecpe frecpx fcvtnu ucvtf fcvtpu fcvtzu frsqrte ~z, ~z",
    "[s]urecpe ursqrte ~v, ~v",
    "[sd]fcmgt fcmeq fcmlt fcmge fcmle ~v, ~v, #0.0",
    "[sd]fcmgt fcmeq fcmlt fcmge fcmle ~z, ~z, #0",
    "[sd]fcvtn~2 ~t, ~W",
    "[d]fcvtxn~2 ~t, ~W",
    "[hs]fcvtl~2 ~U, ~v",
    "[s]fcvtxn ~z, ~y",
    "[bh]smaxv sminv addv umaxv uminv ~z, ~v",
    "[bh]saddlv uaddlv ~y, ~v",
    "addv ~S, v~i32.4s",
    "saddlv ~D, v~i32.4s",
    "fmaxnmv fmaxv fminnmv fminv ~S, v~i32.4s",
    "addp faddp fmaxp fminnmp ~D, v~i32.2d",
    "faddp fmaxnmp fminp ~S, v~i32.2s",
    "[bhsd]sshr ssra srshr srsra ushr usra urshr ursra sri ~v, ~v, #~k",
    "[bhsd]shl sli sqshl sqshlu uqshl ~v, ~v, #~i8",
    "[d]sshr ssra ushr usra sri shl sli ~z, ~z, #~j60",
    "[bhsd]sqshl sqshlu uqshl ~z, ~z, #~i8",
    "[hsd]shrn~2 rshrn~2 sqshrn~2 sqrshrn~2 sqshrun~2 sqrshrun~2 uqshrn~2 uqrshrn~2 ~t, ~W, #~j8",
    "[bhs]sqshrn sqrshrn sqshrun uqshrn uqrshrn ~z, ~y, #~j8",
    "[bhs]sshll~2 ushll~2 ~U, ~v, #~i8",
    "[bhs]sxtl~2 uxtl~2 ~U, ~v",
    "[sd]scvtf fcvtzs ucvtf fcvtzu ~v, ~v, #~k",
    "[sd]scvtf fcvtzs ucvtf fcvtzu ~z, ~z, #~k",
    "[hs]mla mls mul sqdmulh sqrdmulh ~v, ~v, ~E",
    "[hs]smlal~2 smlsl~2 smull~2 umlal~2 umlsl~2 umull~2 sqdmlal~2 sqdmlsl~2 sqdmull~2 ~U, ~v, ~E",
    "[hs]sqdmulh sqrdmulh ~z, ~z, ~E",
    "[hs]sqdmlal sqdmlsl sqdmull ~y, ~z, ~E",
    "[sd]fmla fmls fmul fmulx ~v, ~v, ~e",
    "[sd]fmulx ~z, ~z, ~e",
    "[b]sdot udot ~q, ~v, ~v",
    "[b]sdot udot ~q, ~v, v~i32.4b[~i4]",
    "[bhsd]dup ~v, ~e",
    "[bhs]dup ~v, ~w",
    "dup v~i32.2d, ~x",
    "[bhsd]dup mov ~z, ~e",
    "[bhsd]mov ins ~e, ~e",
    "[bhs]mov ins ~e, ~w",
    "[bhs]umov ~w, ~e",
    "[bh]smov ~w, ~e",
    "[bhs]smov ~x, ~e",
    "[d]umov mov ~x, ~e",
    "[s]mov ~w, ~e",
    "[d]mov ins ~e, ~x",
    "fmov v~i32.d[1], ~x",
    "fmov ~x, v~i32.d[1]",
    "[bhs]movi ~v, #~i256",
    "[hs]movi mvni orr bic ~v, #~i256, lsl #8",
    "[s]movi mvni orr bic ~v, #~i256, lsl #24",
    "[s]movi mvni ~v, #~i256, msl #16",
    "[hs]mvni orr bic ~v, #~i256",
    "movi ~D, #0xff00ff0000ffff00",
    "movi v~i32.2d, #0xffffffff00000000",
    "movi v~i32.2d, #0",
    "fmov v~i32.4s, #1.0",
    "fmov v~i32.2s, #-0.125",
    "fmov v~i32.2d, #2.5",
    "ext v~i32.16b, v~i32.16b, v~i32.16b, #~i16",
    "ext v~i32.8b, v~i32.8b, v~i32.8b, #~i8",
    "tbl tbx v~i32.16b, {v~i32.16b}, v~i32.16b",
    "tbl tbx v~i32.8b, {v3.16b, v4.16b, v5.16b}, v~i32.8b",
    "tbl v~i32.16b, {v30.16b-v1.16b}, v~i32.16b",
    "aese aesd aesmc aesimc v~i32.16b, v~i32.16b",
    "sha1c sha1p sha1m ~Q, ~S, v~i32.4s",
    "sha256h sha256h2 ~Q, ~Q, v~i32.4s",
    "sha1su0 sha256su1 v~i32.4s, v~i32.4s, v~i32.4s",
    "sha1su1 sha256su0 v~i32.4s, v~i32.4s",
    "sha1h ~S, ~S",
    "sha512h sha512h2 ~Q, ~Q, v~i32.2d",
    "sha512su1 rax1 v~i32.2d, v~i32.2d, v~i32.2d",
    "sha512su0 v~i32.2d, v~i32.2d",
    "eor3 bcax v~i32.16b, v~i32.16b, v~i32.16b, v~i32.16b",
    "xar v~i32.2d, v~i32.2d, v~i32.2d, #~i64",
    "[bhsd]ld1 st1 ~L1, [~X]",
    "[bhsd]ld1 st1 ~L2, [~X], ~x",
    "[bhsd]ld1 st1 ~L3, [~X]",
    "[bhsd]ld1 st1 ~L4, [~X]",
    "[bhsd]ld2 st2 ~L2, [~X]",
    "[bhsd]ld3 st3 ~L3, [~X], ~x",
    "[bhsd]ld4 st4 ~L4, [~X]",
    "ld1 st1 {v~i32.16b}, [~X], #16",
    "ld1 st1 {v1.8b, v2.8b}, [~X], #16",
    "ld4 st4 {v1.4s, v2.4s, v3.4s, v4.4s}, [~X], #64",
    "[bhsd]ld1r ~L1, [~X]",
    "[bhsd]ld2r ~L2, [~X]",
    "[bhsd]ld3r ~L3, [~X], ~x",
    "[bhsd]ld4r ~L4, [~X]",
    "ld1 st1 {v~i32.b}[~i16], [~X]",
    "ld1 st1 {v~i32.h}[~i8], [~X], #2",
    "ld2 st2 {v30.s, v31.s}[~i4], [~X], #8",
    "ld3 st3 {v30.d, v31.d, v0.d}[~i2], [~X], ~x",
    "ld4 st4 {v1.b-v4.b}[~i16], [~X]",
    "nosuch ~x",
};

static Str genA64() {
  auto dec = [](int64_t v) { return std::to_string(v); };
  Str l = a64Lines[below(sizeof a64Lines / sizeof *a64Lines)], sizes = "s";
  if (l[0] == '[') {
    size_t e = l.find(']');
    sizes = l.substr(1, e - 1), l = l.substr(e + 1);
  }
  // the names are the words before the last that has no ~ but an ending
  Strs names;
  size_t p = 0;
  for (size_t e; (e = l.find(' ', p)) != Str::npos; p = e + 1) {
    Str w = l.substr(p, e - p);
    if (names.size() && (strpbrk(w.c_str(), "#,[{") || (w[0] == '~')))
      break;
    names.push_back(w);
  }
  if (names.empty())
    return l;
  static const Strs conds = words("eq ne cs cc mi pl vs vc hi ls ge lt gt le hs lo"), three = words("lsl lsr asr"),
                    logic = words("1 0xff 0xffff 0x7ffffffe 0x55555555 0xf0f0f0f0 0x80000000 0x10001 0xe0000003 3 0xffff0000");
  // operands of one word belong to the line where only a name stands before them
  Str rest = l.substr(p), name = names.size() > 1 && rest.find(names.back()) == Str::npos ? pick(names) : names[below((unsigned)names.size())];
  const bool x = chance(50);
  const Str z = Str(1, sizes[below((unsigned)sizes.size())]);
  const int k = (int)Str("bhsd").find(z);
  const bool q = z == "d" || chance(50);
  auto lanes = [](int size, bool full) { return std::to_string((full ? 16 : 8) >> size) + "bhsdq"[size]; };
  auto reg = [&](unsigned w, bool sp) { return below(16) ? cat({w ? "x" : "w", dec(below(31))}) : Str(sp ? w ? "sp" : "wsp" : w ? "xzr"
                                                                                                                                : "wzr"); };
  auto vec = [&](unsigned n = 32) { return cat({"v", dec(below(n))}); };
  const Str f = Str(1, "hsd"[below(3)]);
  Str out;
  const Str t = name + " " + rest;
  for (size_t i = 0; i < t.size(); i++) {
    if (t[i] != '~') {
      out += t[i];
      continue;
    }
    auto count = [&] {
      size_t e;
      unsigned v = (unsigned)std::stoul(t.substr(i + 1), &e);
      i += e;
      return v;
    };
    switch (t[++i]) {
    case 'r': out += reg(x, false); break;
    case 'R': out += reg(x, true); break;
    case 'x': out += reg(1, false); break;
    case 'w': out += reg(0, false); break;
    case 'X': out += reg(1, true); break;
    case 'i':
      if (out.back() == 'v')  // a register's number
        out += dec(below(count()));
      else
        out += num(below(count()));
      break;
    case 'j': out += num(1 + below(count())); break;
    case 'g': out += num((int64_t)below(512) - 256); break;
    case 'l': out += pick(logic); break;
    case 'c': out += pick(conds); break;
    case 'h': out += pick(three); break;
    case 'f': out += f + dec(below(32)); break;
    case 'B': out += "b" + dec(below(32)); break;
    case 'H': out += "h" + dec(below(32)); break;
    case 'S': out += "s" + dec(below(32)); break;
    case 'D': out += "d" + dec(below(32)); break;
    case 'Q': out += "q" + dec(below(32)); break;
    case 'v': out += vec() + "." + lanes(k, q); break;
    case 'u': out += vec() + "." + lanes(k + 1, q); break;
    case 'U': out += vec() + "." + lanes(k + 1, true); break;
    case 'W': out += vec() + "." + lanes(k, true); break;
    case 't': out += vec() + "." + lanes(k - 1, x); break;
    case 'b': out += vec() + "." + lanes(0, q); break;
    case 'q': out += vec() + "." + lanes(2, q); break;
    case '2': out += (rest.find("~t") != Str::npos ? x : q) ? "2" : ""; break;
    case 'e':
    case 'E': out += vec(t[i] == 'E' ? 16 : 32) + "." + z + "[" + dec(below(16u >> k)) + "]"; break;
    case 'z': out += z + dec(below(32)); break;
    case 'y': out += "bhsdq"[k + 1] + dec(below(32)); break;
    case 'k': out += dec(1 + below(8u << k)); break;
    case 'm': {
      static const Strs ext = words("uxtw sxtw");
      const unsigned c = below(5);
      out += cat({"[", reg(1, true), c == 1 ? ", #" + dec(below(512) * 8) : c == 2 ? ", #" + dec((int64_t)below(512) - 256)
                                                                        : c == 3   ? ", " + reg(1, false) + (chance(50) ? ", lsl #" + dec(below(5)) : "")
                                                                        : c == 4   ? ", " + reg(0, false) + ", " + pick(ext) + (chance(50) ? " #" + dec(below(5)) : "")
                                                                                   : "",
                  "]"});
      break;
    }
    case 'n': {
      const Str off = dec((int64_t)below(512) - 256), b = reg(1, true);
      out += chance(50) ? "[" + b + "], #" + off : "[" + b + ", #" + off + "]!";
      break;
    }
    case 'p': {
      const Str off = dec(((int64_t)below(128) - 64) * (chance(50) ? 8 : 16)), b = reg(1, true);
      const unsigned c = below(4);
      out += c == 0 ? "[" + b + "]" : c == 1 ? "[" + b + ", #" + off + "]"
                                  : c == 2   ? "[" + b + "], #" + off
                                             : "[" + b + ", #" + off + "]!";
      break;
    }
    case 'L': {
      const unsigned n = (unsigned)(t[++i] - '0'), first = below(32);
      for (unsigned j = 0; j < n; j++)
        out += (j ? ", v" : "{v") + dec((first + j) % 32) + "." + lanes(k, q);
      out += "}";
      break;
    }
    }
  }
  return out;
}

static Str genArm64() {
  if (chance(93))
    return genA64();
  static const Strs bar = words("sy ish ishst ishld st ld osh oshst oshld nsh nshst nshld #0 #5 #11 #15"),
                    sys = words("cntvct_el0 cntfrq_el0 tpidr_el0 tpidrro_el0 nzcv fpcr fpsr dczid_el0 midr_el1"),
                    zero = words("nop yield isb wfe wfi sev sevl clrex");
  unsigned c = below(10);
  if (c < 3)
    return chance(80) ? pick(zero) : cat({"clrex #", num(below(17))});
  if (c < 7)
    return cat({chance(50) ? "dmb" : "dsb", chance(90) ? cat({" ", pick(bar)}) : ""});
  Str r = chance(85) ? cat({"x", num(below(31))}) : pick(words("xzr w0 w7 sp x30"));
  if (c < 9)
    return cat({"mrs ", r, ", ", pick(sys)});
  return chance(50) ? cat({"isb ", pick(words("sy #15 #3"))}) : cat({"msr ", pick(sys), ", ", r});
}

static Str genRv64() {
  static const Strs set = words("r w rw i o io iorw ir ow"),
                    csr = words("cycle time instret fflags frm fcsr cycleh 0xc00 0xc01 3072"),
                    abi = words("zero ra sp gp tp t0 t1 t2 s0 s1 a0 a1 a2 a3 a4 a5 a6 a7 s2 s11 t3 t6 fp"),
                    zero = words("nop fence fence.i fence.tso pause ecall ebreak");
  unsigned c = below(10);
  Str r = chance(70) ? pick(abi) : cat({"x", num(below(32))});
  if (c < 3)
    return pick(zero);
  if (c < 6)
    return cat({"fence ", pick(set), ", ", pick(set)});
  if (c < 9)
    return cat({"csrr ", r, ", ", pick(csr)});
  if (chance(50))
    return cat({pick(words("csrw csrs csrc")), " ", pick(csr), ", ", r});
  return cat({pick(words("rdcycle rdtime rdinstret")), " ", r});
}

// Blackfin's integer and system instructions
static Str genBfin() {
  static const Strs zero = words("NOP RTS RTI RTX RTN RTE IDLE CSYNC SSYNC EMUEXCPT UNLINK"),
                    sys = words("ASTAT RETS LC0 LT0 LB0 LC1 LT1 LB1 CYCLES CYCLES2 USP SEQSTAT SYSCFG RETI RETX RETN RETE EMUDAT"),
                    dag = words("I0 I1 I2 I3 M0 M1 M2 M3 B0 B1 B2 B3 L0 L1 L2 L3"),
                    flag = words("AZ AN AQ AC0 AC1 AV0 AV0S AV1 AV1S V VS AC0_COPY V_COPY RND_MOD"),
                    lines = words("CLI;%d STI;%d JUMP;(%p) CALL;(%p) CALL;(PC;+;%p) JUMP;(PC;+;%p) RAISE;%n EXCPT;%n TESTSET;(%p) "
                                  "%d=CC CC=%d CC=!CC PREFETCH;[%p] PREFETCH;[%p++] FLUSHINV;[%p] FLUSHINV;[%p++] FLUSH;[%p] FLUSH;[%p++] "
                                  "IFLUSH;[%p] IFLUSH;[%p++] CC=%f CC|=%f CC&=%f CC^=%f %f=CC %f|=CC %f&=CC %f^=CC "
                                  "[--SP]=(R7:%8,P5:%6) [--SP]=(R7:%8) [--SP]=(P5:%6) (R7:%8,P5:%6)=[SP++] (R7:%8)=[SP++] (P5:%6)=[SP++] "
                                  "IF;CC;%r=%r IF;!CC;%r=%r CC=%d==%d CC=%p<%p CC=%d<=%d CC=%d<%d;(IU) CC=%p<=%p;(IU) CC=%r==%r CC=%d==%n CC=%p<%n "
                                  "CC=%d<=%n CC=%d<%n;(IU) CC=%p<=%n;(IU) %d>>>=%d %d>>=%d %d<<=%d %d*=%d DIVQ;(%d,%d) DIVS;(%d,%d) %d=%d.L;(X) "
                                  "%d=%d.L;(Z) %d=%d.B;(X) %d=%d.B;(Z) %d=%d.L %d=-%d %d=~%d %p-=%p %p=%p<<%n %p=%p>>%n %p+=%p;(BREV) "
                                  "CC=!BITTST;(%d,%n) CC=BITTST;(%d,%n) BITSET;(%d,%n) BITTGL;(%d,%n) BITCLR;(%d,%n) %d>>>=%n %d>>=%n %d<<=%n "
                                  "%d=%d+%d %d=%d-%d %d=%d&%d %d=%d|%d %d=%d^%d %p=%p+%p %p=%p+(%p<<%n) %d=(%d+%d)<<%n %p=(%p+%p)<<%n "
                                  "%r=%n %r=%n;(X) %r=%n;(Z) %r+=%n %r=%i %r=%i;(X) %r=%i;(Z) %r.L=%i %r.H=%i %x=%i;(X) %x=%i;(Z) %d.L=ONES;%d %d.L=SIGNBITS;%d %d=PACK;(%d.L,%d.H) %d=PACK;(%d.H,%d.L) "
                                  "%d=MAX(%d,%d) %d=MIN(%d,%d) %d=ABS;%d %d=%d>>>%n %d=%d<<%n %d=%d>>%n %x=%x %x=%x %x=%x %x=%x "
                                  "[--SP]=%x [--SP]=%x %x=[SP++] %x=[SP++] %r=[%p] %r=[%p++] %r=[%p--] [%p]=%r [%p++]=%r [%p--]=%r %d=W[%p];(Z) "
                                  "%d=W[%p++];(X) %d=W[%p--];(Z) %d=B[%p];(X) %d=B[%p++];(Z) W[%p]=%d W[%p++]=%d B[%p]=%d B[%p--]=%d "
                                  "%r=[%p+%o] %r=[%p-%o] %r=[%p+%o] [%p+%o]=%r [%p-%o]=%r %d=W[%p+%o];(Z) %d=W[%p+%o];(X) %d=W[%p-%o];(X) W[%p+%o]=%d "
                                  "W[%p-%o]=%d %d=B[%p+%o];(Z) %d=B[%p-%o];(X) B[%p+%o]=%d %j+=%m %j-=%m %j+=%m;(BREV) %d=[%j++%m] %d=[%p++%p] [%p++%p]=%d %d.L=W[%p++%p] W[%p++%p]=%d.H %d=W[%p++%p];(X) %d=W[%p++%p] [%j++%m]=%d %d=W[%p] %d=[%j] %d=[%j++] %d=[%j--] [%j]=%d [%j++]=%d %p=[%j]");
  if (chance(8))
    return pick(zero);
  Str s;
  const Str l = pick(lines);
  for (size_t i = 0; i < l.size(); i++) {
    if (l[i] == ';') {
      s += " ";
      continue;
    }
    if (l[i] != '%') {
      s += chance(85) ? cat({chance(15) && !isalnum(l[i]) && !strchr(".:+-<>=!&|^[", l[i]) ? " " : "", Str(1, l[i])}) : Str(1, (char)tolower(l[i]));
      continue;
    }
    auto d = [] { return cat({"R", std::to_string(below(8))}); };
    auto p = [] { return chance(85) ? cat({"P", std::to_string(below(6))}) : Str(chance(50) ? "SP" : "FP"); };
    switch (l[++i]) {
    case 'd': s += d(); break;
    case 'p': s += p(); break;
    case 'r': s += chance(50) ? d() : p(); break;
    case 'j': s += cat({"I", std::to_string(below(4))}); break;
    case 'm': s += cat({"M", std::to_string(below(4))}); break;
    case 'f': s += pick(flag); break;
    case 'x':
      s += chance(50) ? pick(sys) : chance(50) ? pick(dag)
                                : chance(50)   ? d()
                                               : p();
      break;
    case '8': s += std::to_string(below(8)); break;
    case '6': s += std::to_string(below(6)); break;
    case 'n': s += num(chance(60) ? (int64_t)below(4) + (chance(20) ? -4 : 0) : (int64_t)below(80) - 8 * chance(30)); break;
    case 'o': s += num((int64_t)below(chance(60) ? 20 : 40000) * (chance(70) ? 4 : 1)); break;
    case 'i': s += num(chance(70) ? (int64_t)below(70000) : -(int64_t)below(33000)); break;
    }
  }
  return s;
}

static Str slurp(const Str& path) {
  Str s;
  if (FILE* f = fopen(path.c_str(), "rb")) {
    char b[4096];
    size_t n;
    while ((n = fread(b, 1, sizeof b, f)))
      s.append(b, n);
    fclose(f);
  }
  return s;
}
static void spit(const Str& path, const Str& s) {
  FILE* f = fopen(path.c_str(), "wb");
  if (!f || fwrite(s.data(), 1, s.size(), f) != s.size()) {
    fprintf(stderr, "asmdiff: cannot write %s\n", path.c_str());
    exit(2);
  }
  fclose(f);
}

// the source lines FILE:LINE: an error message (not a warning) names, made 0-based
static std::vector<unsigned> errLines(const Str& err, const Str& file) {
  std::vector<unsigned> v;
  for (size_t p = 0; (p = err.find(file + ":", p)) != Str::npos; p += file.size()) {
    unsigned n = (unsigned)atoi(err.c_str() + p + file.size() + 1);
    Str msg = err.substr(p, err.find('\n', p) - p);
    if (n && (p == 0 || err[p - 1] == '\n' || err[p - 1] == '/') &&
        (msg.find(": Error:") != Str::npos || msg.find(": error:") != Str::npos))
      v.push_back(n - 1);
  }
  return v;
}

// a function's instructions from objdump -d, up to its symbol's size (not the
// padding after it): their bytes as objdump shows them and their text
struct Insn {
  Str hex, text;
};
typedef std::map<Str, std::vector<Insn>> Funcs;
static Funcs disasm(const Str& pre, const Str& obj, const Str& out) {
  Funcs fs;
  std::map<Str, size_t> size;
  if (system(cat({pre, "nm -S --defined-only ", obj, " > ", out}).c_str()))
    exit(2);
  Str s = slurp(out), cur;
  for (size_t p = 0, e; p < s.size(); p = e + 1) {
    e = s.find('\n', p);
    Strs f = words(s.substr(p, e - p).c_str());
    if (f.size() == 4)
      size[f[3]] = strtoul(f[1].c_str(), nullptr, 16);
    if (e == Str::npos)
      break;
  }
  if (system(cat({pre, "objdump -dz --insn-width=16 ", obj, " > ", out}).c_str()))
    exit(2);
  s = slurp(out);
  size_t at = 0;
  for (size_t p = 0, e; p < s.size(); p = e + 1) {
    e = s.find('\n', p);
    if (e == Str::npos)
      e = s.size();
    Str l = s.substr(p, e - p);
    size_t a = l.find(" <"), b = l.find(">:");
    if (a != Str::npos && b != Str::npos && l[0] != ' ') {
      cur = l.substr(a + 2, b - a - 2);
      fs[cur], at = 0;
      continue;
    }
    size_t t1 = l.find(":\t");
    if (cur.empty() || t1 == Str::npos || at >= size[cur])
      continue;
    size_t t2 = l.find('\t', t1 + 2);
    Insn in;
    for (char ch : l.substr(t1 + 2, t2 == Str::npos ? Str::npos : t2 - t1 - 2))
      if (ch != ' ')
        in.hex += ch;
    in.text = t2 == Str::npos ? "" : l.substr(t2 + 1);
    at += in.hex.size() / 2;
    fs[cur].push_back(in);
  }
  return fs;
}
static Str hexOf(const std::vector<Insn>& v, size_t from, size_t to) {
  Str s;
  for (size_t i = from; i < to; i++)
    s += v[i].hex;
  return s;
}
static Str textOf(const std::vector<Insn>& v, size_t from, size_t to) {
  Str s;
  for (size_t i = from; i < to; i++)
    s += cat({i > from ? "; " : "", v[i].text});
  return s;
}

int main(int argc, char** argv) {
  Str target = "x86-64", rivr = "build/rivr", dir = ".", flags = "-O2";
  unsigned count = 500;
  bool verbose = false;
  rs = 1;
  for (int i = 1; i < argc; i++) {
    Str a = argv[i];
    if (a == "-v")
      verbose = true;
    else if (i + 1 < argc && a == "--target")
      target = argv[++i];
    else if (i + 1 < argc && a == "--seed")
      rs = strtoull(argv[++i], nullptr, 0) * 0x9e3779b97f4a7c15ull | 1;
    else if (i + 1 < argc && a == "--count")
      count = (unsigned)atoi(argv[++i]);
    else if (i + 1 < argc && a == "--rivr")
      rivr = argv[++i];
    else if (i + 1 < argc && a == "--dir")
      dir = argv[++i];
    else if (i + 1 < argc && a == "--flags")
      flags = argv[++i];
    else {
      fprintf(stderr, "usage: asmdiff [--target x86-64|i386|arm64|rv64|bfin] [--seed N] [--count N] [--rivr PATH]\n"
                      "               [--dir DIR] [--flags RIVR-OPTIONS] [-v]\n");
      return 2;
    }
  }
  Str pre, asFlags, under;  // under: before a C name
  Str (*gen)() = genX86;
  x64 = target == "x86-64";
  if (target == "x86-64")
    pre = "x86_64-linux-gnu-";
  else if (target == "i386")
    pre = "i686-linux-gnu-", asFlags = "--32";
  else if (target == "arm64")
    pre = "aarch64-linux-gnu-", gen = genArm64, asFlags = "-march=armv8.6-a+fp16+crypto+sha3+rcpc+pauth";
  else if (target == "rv64")
    pre = "riscv64-linux-gnu-", gen = genRv64, asFlags = "-march=rv64g_zihintpause";
  else if (target == "bfin")
    pre = "bfin-elf-", gen = genBfin, under = "_", flags += " --cpu -wa371";  // (no nops before a quick RTS)
  else {
    fprintf(stderr, "asmdiff: no target %s\n", target.c_str());
    return 2;
  }

  Strs lines;
  for (unsigned i = 0; i < count; i++)
    lines.push_back(gen());
  std::vector<bool> rvOk(count, true), asOk(count, true);

  // rivr: function fI on line I+1, the empty function fE after them; a
  // rejected line's function becomes empty until the file compiles
  Str c = dir + "/t.c", s = dir + "/t.s";
  for (;;) {
    Str src;
    for (unsigned i = 0; i < count; i++) {
      Str t;
      for (char ch : lines[i])
        t += ch == '%' ? "%%" : Str(1, ch);
      src += rvOk[i] ? cat({"void f", std::to_string(i), "(void) { __asm__ volatile(\"", t, "\" : :); }\n"})
                     : cat({"void f", std::to_string(i), "(void) {}\n"});
    }
    spit(c, src + "void fE(void) {}\n");
    if (!system(cat({"timeout 120 ", rivr, " --target ", target, " ", flags, " -w -c ", c, " -o ", dir, "/t.o 2> ", dir,
                     "/t.err"})
                    .c_str()))
      break;
    std::vector<unsigned> bad = errLines(slurp(dir + "/t.err"), c);
    bool any = false;
    for (unsigned n : bad)
      if (n < count && rvOk[n])
        rvOk[n] = false, any = true;
    if (!any) {
      fprintf(stderr, "asmdiff: rivr failed without naming a line:\n%s", slurp(dir + "/t.err").c_str());
      return 2;
    }
  }
  // GNU as: line I's instruction on line 4I+4, a rejected one left out
  for (;;) {
    Str src = ".text\n";
    for (unsigned i = 0; i < count; i++)
      src += cat({".globl ", under, "f", std::to_string(i), "\n", under, "f", std::to_string(i), ":\n", asOk[i] ? lines[i] : "",
                  target == "bfin" ? ";" : "", "\n.size ", under, "f", std::to_string(i), ", .-", under, "f", std::to_string(i), "\n"});
    spit(s, src);
    if (!system(cat({pre, "as ", asFlags, " -o ", dir, "/a.o ", s, " 2> ", dir, "/a.err"}).c_str()))
      break;
    bool any = false;
    for (unsigned n : errLines(slurp(dir + "/a.err"), s))
      if (n % 4 == 3 && n / 4 < count && asOk[n / 4])
        asOk[n / 4] = false, any = true;
    if (!any) {
      fprintf(stderr, "asmdiff: as failed without naming a line:\n%s", slurp(dir + "/a.err").c_str());
      return 2;
    }
  }

  Funcs rf = disasm(pre, dir + "/t.o", dir + "/t.dis"), af = disasm(pre, dir + "/a.o", dir + "/a.dis");
  const std::vector<Insn>& emp = rf[under + "fE"];
  unsigned same = 0, alt = 0, bad = 0, rvOnly = 0, asOnly = 0, none = 0;
  std::map<Str, unsigned> missing;
  for (unsigned i = 0; i < count; i++) {
    Str nm = cat({under, "f", std::to_string(i)});
    if (!rvOk[i]) {
      if (asOk[i])
        asOnly++, missing[lines[i].substr(0, lines[i].find(' '))]++;
      else
        none++;
      if (verbose)
        printf("%s: %s\n", asOk[i] ? "unsupported" : "invalid", lines[i].c_str());
      continue;
    }
    const std::vector<Insn>&r = rf[nm], &a = af[nm];
    if (!asOk[i]) {
      rvOnly++;
      printf("ACCEPTS INVALID: %s\n  rivr: %s\n", lines[i].c_str(), textOf(r, 0, r.size()).c_str());
      continue;
    }
    // the asm's instructions between the empty function's first k and its rest
    bool ok = false;
    size_t n = r.size() >= emp.size() ? r.size() - emp.size() : 0, k = 0;
    for (; r.size() >= emp.size() && k <= emp.size() && !ok; k++)
      ok = hexOf(r, 0, k) == hexOf(emp, 0, k) && hexOf(r, k + n, r.size()) == hexOf(emp, k, emp.size()) &&
           hexOf(r, k, k + n) == hexOf(a, 0, a.size());
    if (ok) {
      same++;
      if (verbose)
        printf("same: %s\n", lines[i].c_str());
      continue;
    }
    k = 0;
    while (k < emp.size() && k < r.size() && r[k].hex == emp[k].hex)
      k++;
    Str rt = textOf(r, k, k + n), at = textOf(a, 0, a.size());
    if (rt == at && hexOf(r, k + n, r.size()) == hexOf(emp, k, emp.size())) {
      alt++;
      printf("other encoding: %s\n  rivr: %s\n  as:   %s\n", lines[i].c_str(), hexOf(r, k, k + n).c_str(),
             hexOf(a, 0, a.size()).c_str());
      continue;
    }
    bad++;
    printf("MISMATCH: %s\n  rivr: %s  [%s]\n  as:   %s  [%s]\n", lines[i].c_str(), textOf(r, 0, r.size()).c_str(),
           hexOf(r, 0, r.size()).c_str(), at.c_str(), hexOf(a, 0, a.size()).c_str());
  }
  printf("%s: %u lines: %u same, %u other encoding, %u MISMATCH, %u ACCEPTS INVALID, %u unsupported, %u invalid\n",
         target.c_str(), count, same, alt, bad, rvOnly, asOnly, none);
  if (!missing.empty()) {
    printf("unsupported:");
    for (auto& m : missing)
      printf(" %s(%u)", m.first.c_str(), m.second);
    printf("\n");
  }
  return bad || rvOnly ? 1 : 0;
}
