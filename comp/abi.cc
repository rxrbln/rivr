// rivr - C calling conventions of the targets
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Where every argument and result goes, scalars and aggregates, after the
// psABI of each target: System V x86-64 (eightbyte classes INTEGER, SSE,
// MEMORY), AAPCS64 (homogeneous float aggregates, composites up to 16 bytes
// in registers, larger by reference, x8 for indirect results), RISC-V
// LP64D (flattened structs of one or two fields in float registers, the
// integer convention otherwise, half in a register and half on the stack
// at the end) and on RV32 ILP32D, ILP32F and ILP32 (the same with words of 4
// bytes, floats beyond the ABI's registers as integers, 64-bit pairs in any
// two registers), 64-bit PowerPC ELFv2 (the parameter save area, doubleword k
// in r3+k, homogeneous float aggregates in f1-f13, past them as words) and 32-bit PowerPC
// System V (aggregates by reference and returned through memory), IA-64
// software conventions (eight argument slots in out0-7, floats and
// homogeneous float aggregates in f8-f15 taking their slots, past them in
// out0-7, the rest at 16(sp); results in r8-r11 or f8-f15, larger ones
// through memory at r8),
// AAPCS32 with the VFP variant (s0-s15 back-filled for floats, doubles and
// homogeneous float aggregates, r0-r3 for words, even pairs for 8-byte
// aligned ones, composites split between r0-r3 and the stack), Alpha
// (six argument slots, $16-$21 or $f16-$f21 by the word's class, the rest at
// 0(sp); aggregates by value as words in the integer slots, _Complex as two
// floats; results in $0 or $f0, _Complex in $f0 and $f1, aggregates through
// memory at $16), MIPS o32 (the argument words as a
// memory image with a0-a3 for the first four, at most two leading floats in
// f12 and f14, aggregates returned through memory) and n64 (eight doubleword
// slots, a float in f12+k for slot k, also an aggregate's doubles; one or two
// float fields returned in f0 and f2, up to 16 bytes in v0 and v1), SPARC V8 (all words, floats too,
// in %o0-%o5 then the stack, 64-bit pairs high word first and unaligned,
// aggregates by reference and returned through the hidden word at 64(%sp))
// and SPARC V9 (16 slots, %o0-%o5 then the stack, float scalars and struct
// fields in %f by position, struct words with other data in the integer
// slots, unions there as a whole; up to 32 bytes returned in registers),
// Linux m68k (as GCC implements it, the compatibility reference: everything
// on the stack in words, aggregates as their memory image, below a word
// right-justified; results in d0/d1 or fp0, pointers in a0 as well,
// aggregates of 1, 2, 4 or 8 bytes in d0/d1, one float field in fp0, others
// through memory at a1), the PA-RISC 32-bit runtime (four argument words in
// r26-r23, floats in fr4-fr7, aggregates up to 8 bytes right-justified,
// larger by reference, results in r28/r29 or fr4, a result address in r28),
// Linux SH-4 (as GCC implements it, the compatibility reference: words in
// r4-r7, singles in fr4-fr11 with the pair's halves swapped on little
// endian, doubles in dr4-dr10; an argument that does not fit whole into the
// rest goes on the stack, the later ones may still take registers;
// aggregates as words, a record of one float as that float; results in
// r0/r1, fr0 or dr0, aggregates of an integer mode there, others through
// memory at r2), Linux/i860 (as the i860 port's GCC implements it: words in
// r16-r27, 64-bit pairs in the next two unaligned, floats in the words
// f8-f15, doubles at an even one; an argument that does not fit goes to the
// stack aligned to its size, the class's registers counted on; aggregates
// always on the stack, results in r16/r17 or f8, aggregates through memory
// at r16), the PA-RISC 64-bit runtime (HP's 64-Bit Runtime Architecture for
// PA-RISC 2.0, 5.3 and 5.4: eight doubleword slots,
// r26-r19 or fr4-fr11 by position, aggregates left-justified in the
// integer slots from an even one when larger than a doubleword, split
// with the stack, none by reference; up to 16 bytes returned in r28/r29,
// larger through memory at r28), Linux/AVR32 (as GCC implements it, the
// compatibility reference: words in the first free of r12-r8, 64-bit values
// in r11:r10 or r9:r8, high word first; aggregates of 1, 2, 4 or 8 bytes as
// integers, others and those behind '...' on the stack; results in r12 or
// r11:r10, other aggregates through memory at r12), and avr-gcc
// (arguments of their size rounded up to even in registers from r25 down to
// r8, the first that does not fit and all after it on the stack unaligned;
// results of up to 8 bytes ending at r25 in 2, 4 or 8 bytes, larger ones
// through memory), and System V i386 (everything on the stack in 4-byte
// steps, aggregates as their memory image; results in eax, edx:eax or
// st(0), aggregates through memory at a hidden pointer that the callee
// pops and returns in eax). Union fields overlap;
// RISC-V never passes unions in float registers.
#include "abi.h"

namespace {

enum StackKind : u8 { SK_ST,
                      SK_DW_ABOVE,
                      SK_G_ABOVE,
                      SK_DW_HOME,
                      SK_G_HOME,
                      SK_ELFV2 };
struct CCDesc {
  u8 ngpr, nfpr, maxi, maxf;
  StackKind sk;
  u8 nreg, word, align;
};
constexpr CCDesc ccDesc[] = {
    {6, 8, 7, 8, SK_ST, 0, 0, 1},        // CC_SYSV_X64
    {8, 8, 8, 8, SK_ST, 0, 0, 1},        // CC_AAPCS64
    {8, 8, 8, 8, SK_ST, 0, 0, 1},        // CC_LP64D
    {8, 13, 8, 8, SK_ELFV2, 0, 8, 1},    // CC_ELFV2
    {8, 8, 8, 8, SK_ST, 0, 0, 8},        // CC_PPC32
    {8, 8, 4, 8, SK_DW_ABOVE, 8, 8, 1},  // CC_IA64
    {8, 8, 4, 8, SK_ST, 0, 0, 8},        // CC_AAPCS32
    {8, 8, 7, 8, SK_DW_ABOVE, 6, 8, 1},  // CC_ALPHA
    {8, 8, 8, 8, SK_DW_HOME, 4, 4, 1},   // CC_O32
    {8, 8, 8, 8, SK_DW_ABOVE, 8, 8, 1},  // CC_N64
    {8, 8, 6, 8, SK_G_ABOVE, 6, 4, 1},   // CC_SPARC32
    {8, 8, 6, 8, SK_DW_ABOVE, 6, 8, 1},  // CC_SPARC64
    {8, 8, 2, 2, SK_ST, 0, 0, 1},        // CC_M68K
    {8, 8, 8, 8, SK_G_ABOVE, 4, 4, 8},   // CC_PA32
    {8, 8, 2, 2, SK_ST, 0, 0, 1},        // CC_SH4
    {8, 8, 12, 4, SK_ST, 0, 0, 1},       // CC_I860
    {8, 8, 8, 8, SK_DW_HOME, 8, 8, 16},  // CC_PA64
    {8, 8, 4, 0, SK_ST, 0, 0, 1},        // CC_AVR
    {8, 8, 3, 1, SK_ST, 0, 0, 1},        // CC_I386
    {8, 8, 3, 0, SK_G_HOME, 3, 4, 1},    // CC_BFIN
    {5, 8, 5, 0, SK_ST, 0, 0, 1},        // CC_BPF
    {4, 8, 5, 4, SK_ST, 0, 0, 1},        // CC_MS_X64
    {8, 8, 8, 8, SK_ST, 0, 0, 1},        // CC_ILP32D
    {8, 8, 8, 8, SK_ST, 0, 0, 1},        // CC_ILP32F
    {8, 0, 8, 0, SK_ST, 0, 0, 1},        // CC_ILP32
    {5, 0, 5, 0, SK_ST, 0, 0, 1},        // CC_AVR32
    {8, 8, 8, 8, SK_ST, 0, 0, 1},        // CC_JIT
};
static_assert(countof(ccDesc) == CC_JIT + 1, "ccDesc size");

// System V x86-64 ABI 3.5.7, AAPCS64 appendix B, System V PowerPC ABI 6-6
constexpr VaDesc vaX64 = {{{6, 8, 0, IT_W}, {8, 16, 48, IT_VF64}}, 176, 0, false, false, "__va_list_tag", {{"gp_offset", 4, false, VA_INTS, 8, 0}, {"fp_offset", 4, false, VA_FLOATS, 16, 48}, {"overflow_arg_area", 0, false, VA_STACK, 0, 0}, {"reg_save_area", 0, false, VA_SAVED, 0, 0}}};
constexpr VaDesc vaArm64 = {{{8, 8, 0, IT_W}, {8, 16, 64, IT_F128}}, 192, 0, false, false, "__va_list", {{"__stack", 0, false, VA_STACK, 0, 0}, {"__gr_top", 0, false, VA_SAVED, 0, 64}, {"__vr_top", 0, false, VA_SAVED, 0, 192}, {"__gr_offs", 4, true, VA_INTS, 8, -64}, {"__vr_offs", 4, true, VA_FLOATS, 16, -128}}};
constexpr VaDesc vaPpc32 = {{{8, 4, 0, IT_W}, {8, 8, 32, IT_F64}}, 96, 0, false, false, "__va_list_tag", {{"gpr", 1, false, VA_INTS, 1, 0}, {"fpr", 1, false, VA_FLOATS, 1, 0}, {"overflow_arg_area", 0, false, VA_STACK, 0, 0}, {"reg_save_area", 0, false, VA_SAVED, 0, 0}}};
// the Alpha calling standard: floats of the registers below the integers, which the stack's follow
constexpr VaDesc vaAlpha = {{{6, 8, -48, IT_W}, {6, 8, -96, IT_F64}}, 0, 0, true, false, "__va_list_tag", {{"__base", 0, false, VA_STACK, 0, -48}, {"__offset", 4, true, VA_INTS, 8, 0}}};
// SH-4 (GCC): the floats, as doubles, then the integers; aligned to 8 bytes in the slot
constexpr VaDesc vaSh4 = {{{4, 4, 32, IT_W, 4}, {8, 4, 0, IT_F64, 4, true}}, 56, 0, false, false, "__va_list_tag", {{"__va_next_o", 0, false, VA_SAVED_INTS, 4, 32}, {"__va_next_o_limit", 0, false, VA_SAVED, 0, 48}, {"__va_next_fp", 0, false, VA_SAVED_FLOATS, 4, 0}, {"__va_next_fp_limit", 0, false, VA_SAVED, 0, 32}, {"__va_next_stack", 0, false, VA_STACK, 0, 0}}};
// all on the stack: System V i386 and m68k, Apple's arm64
constexpr VaDesc vaStack32 = {{}, 0, 4, false, true, nullptr, {}}, vaM68k = {{}, 0, 4, false, false, nullptr, {}};
constexpr VaDesc vaDarwin = {{}, 0, 16, false, true, nullptr, {}};
// the caller's home area: Microsoft x64, ELFv2 2.2.3
constexpr VaDesc vaWin64 = {{{4, 8, 0, IT_W}}, 0, 8, false, true, nullptr, {}}, vaElfV2 = {{{8, 8, 32, IT_W}}, 0, 16, true, true, nullptr, {}};
// MIPS o32 and SPARC V8 (words), SPARC V9
constexpr VaDesc vaO32 = {{{4, 4, 0, IT_W}}, 0, 8, true, false, nullptr, {}}, vaSparc = {{{6, 4, 68, IT_W}}, 0, 4, false, false, nullptr, {}}, vaSparc64 = {{{6, 8, 128, IT_W}}, 0, 16, true, false, nullptr, {}};
// the callee's, below the stack arguments: the RISC-V psABI's a0-a7, AAPCS32's r0-r3, MIPS n64's
constexpr VaDesc vaRv64 = {{{8, 8, -64, IT_W}}, 0, 16, true, false, nullptr, {}}, vaRv32 = {{{8, 4, -32, IT_W}}, 0, 8, true, false, nullptr, {}}, vaArm32 = {{{4, 4, -16, IT_W}}, 0, 8, false, false, nullptr, {}}, vaN64 = {{{8, 8, -64, IT_W}}, 0, 16, true, false, nullptr, {}};
// IA-64: below the stack arguments and their scratch area; the caller's home area of PA-RISC 2.0 and Blackfin
constexpr VaDesc vaIa64 = {{{8, 8, -64, IT_W}}, 0, 16, true, false, nullptr, {}}, vaPa64 = {{{8, 8, 0, IT_W}}, 0, 16, true, false, nullptr, {}}, vaBfin = {{{3, 4, 0, IT_W}}, 0, 4, true, false, nullptr, {}};
// PA-RISC 1.1: arguments grow down, a va_list is the end of the next one
constexpr VaDesc vaPa32 = {{{4, -4, -36, IT_W}}, 0, 8, true, false, nullptr, {}};
// System V i860: words of f8-f15, then r16-r27
constexpr VaDesc vaI860 = {{{12, 4, 32, IT_W}, {8, 4, 0, IT_F64, 0, true}}, 80, 0, false, false, "__va_list_tag", {{"ireg_used", 4, false, VA_INTS, 1, 0}, {"freg_used", 4, false, VA_FLOATS, 1, 0}, {"reg_base", 0, false, VA_SAVED, 0, 0}, {"mem_ptr", 0, false, VA_STACK, 0, 0}}};
// AVR (avr-gcc): with '...' all arguments are on the stack, bytes without padding
constexpr VaDesc vaAvr = {{}, 0, 1, false, false, nullptr, {}};

struct Abi {
  const IRModule& M;
  AbiSig& sig;
  u32 g = 0, fr = 0, st = 0;  // next integer and float register, stack bytes
  u32 dw = 0;                 // ELFv2 parameter save area doubleword, MIPS argument word or slot
  bool anyStack = false;
  bool variadic = false;
  // AAPCS32 6.4.1: a function with '...' has the base standard, floats as integers
  bool base32() const { return variadic && M.cc == CC_AAPCS32; }
  bool gpr = false;   // o32: a non-float argument came first
  bool full = false;  // AVR: the rest goes on the stack, AVR32: this argument
  u32 csize = 0;      // the C size of the scalar being placed, 0 unknown
  u32 vr = 0;         // ELFv2: the next vector register
  u32 elsewhere = 0;  // i386 Windows: bytes of parameters not on the stack

  // Microsoft x64: stack arguments follow the home space of the four in registers
  Abi(const IRModule& m, AbiSig& s) : M(m), sig(s) {
    if (M.cc == CC_MS_X64)
      st = 32;
  }

  u32 ngpr() const { return ccDesc[M.cc].ngpr; }
  u32 nfpr() const { return ccDesc[M.cc].nfpr; }
  static u32 words(u32 size) { return (size + 7) / 8; }
  // the words of an IR value after legalization
  u32 pieceWords(u8 ty) const {
    u32 b = ty == IT_I64 ? 64 : ty == IT_I32 ? 32
                                             : 0;
    return b > M.wordBits ? b / M.wordBits : 1;
  }

  RIVR_NOINLINE void loc(Vec<ArgLoc>& out, bool stack, bool fp, u32 reg, i32 off) {
    ArgLoc l;
    l.stack = stack;
    l.fp = fp;
    l.reg = (u16)reg;
    l.off = off;
    out.push(l);
    anyStack |= stack;
  }
  RIVR_NOINLINE void stackSlot(u32 bytes, bool fp) {
    loc(sig.locs, true, fp, 0, (i32)st);
    st += bytes;
  }
  static AbiPiece piece(u8 ty, u8 size, bool sign, u32 off) { return AbiPiece{ty, size, sign, 0, off}; }

  // --- aggregates ---

  // n members of s bytes: all leaves floats of one size, covering the
  // aggregate without padding, at most max members (union members overlap,
  // the largest counts, as in clang's isHomogeneousAggregate)
  RIVR_NOINLINE u32 homogeneous(const AbiArg& a, u32 max, u32& s) {
    // GCC: AAPCS and ELFv2 without arrays [0], the others but IA-64 without flexible ones
    const bool strict = M.cc == CC_AAPCS64 || M.cc == CC_AAPCS32 || M.cc == CC_ELFV2;
    const u8 kind = a.leaves.n ? a.leaves[0].kind : (u8)AK_INT;
    if ((kind != AK_FLOAT && kind != AK_VEC) || a.zeros > (strict ? 0 : 1 + (M.cc == CC_IA64)))
      return 0;
    s = a.leaves[0].size;
    u32 n = a.size / s;
    if (n > max || n * s != a.size)
      return 0;
    u64 covered = 0;
    for (const AbiLeaf& l : a.leaves) {
      if (l.kind != kind || l.size != s || l.off % s)
        return 0;
      covered |= 1ull << (l.off / s);
    }
    return covered == (1ull << n) - 1 ? n : 0;
  }
  RIVR_NOINLINE void floatPieces(u32 n, u32 s, AbiPart& p) {
    for (u32 k = 0; k < n; k++)
      p.pieces.push(piece(floatTy(s), (u8)s, false, k * s));
  }
  // AAPCS64, ELFv2: n vectors of 16 bytes in registers of the unit
  RIVR_NOINLINE bool vecPieces(const AbiArg& a, u32 n, u32 s, AbiPart& p) {
    if (s != 16 || a.leaves[0].kind != AK_VEC || !M.vec.casts)
      return false;
    for (u32 k = 0; k < n; k++)
      p.pieces.push(piece(IT_VF64, 16, false, 16 * k));
    return true;
  }
  // AAPCS64: n long doubles (or vectors without the unit) in halves, each in one register
  RIVR_NOINLINE void quadPieces(u32 n, AbiPart& p, Vec<ArgLoc>& out, u32& r) {
    for (u32 k = 0; k < 2 * n; k++) {
      p.pieces.push(piece(IT_W, 8, false, 8 * k));
      loc(out, false, true, r, 0);
      out.back().high = k & 1;
      r += k & 1;
    }
  }
  static u8 floatTy(u32 size) { return size == 2 ? (u8)IT_F16 : size == 4 ? (u8)IT_F32
                                                            : size > 8    ? (u8)IT_F128
                                                                          : (u8)IT_F64; }
  // quadword aligned aggregates start at an even doubleword
  void evenSlot(const AbiArg& a) { dw += a.align >= 16 && (dw & 1); }
  RIVR_NOINLINE void slot(u32 k, u32 nreg, bool fp, i32 base, u32 scale, u32 reg = ~0u) {
    if (k < nreg)
      loc(sig.locs, false, fp, reg == ~0u ? k : reg, 0);
    else
      loc(sig.locs, true, fp, 0, base + (i32)(scale * k));
  }
  // word k of the memory image as words of wb bytes
  AbiPiece imageWord(const AbiArg& a, u32 k, u32 wb = 8, bool clamp = false) {
    // MIPS n64, little endian: GCC expects a word sign-extended, as any
    if (M.cc == CC_N64 && !M.bigEndian && a.size == 4)
      return piece(IT_W, 4, true, 0);
    AbiPiece x = piece(IT_W, clamp && a.size < wb ? (u8)a.size : (u8)wb, false, wb * k);
    // big-endian ELFv2 and m68k aggregates below a word are right-justified
    if ((M.cc == CC_M68K || (M.cc == CC_ELFV2 && M.bigEndian)) && a.size < wb)
      x.shift = (u8)(8 * (wb - a.size));
    return x;
  }
  RIVR_NOINLINE void imageWords(const AbiArg& a, AbiPart& p, u32 wb = 8, bool clamp = false) {
    for (u32 k = 0; k < (a.size + wb - 1) / wb; k++)
      p.pieces.push(imageWord(a, k, wb, clamp));
  }
  // System V AMD64 ABI §3.2.3: merging an x87 eightbyte with INTEGER yields INTEGER; any
  // remaining X87UP must still follow X87.
  static bool x64Extended(const AbiArg& a, bool& x87) {
    bool extended = false, sse = false, integers[2] = {};
    for (const AbiLeaf& l : a.leaves)
      if (l.kind == AK_FLOAT) {
        extended |= l.size == 16;
        sse |= l.size != 16;
      } else if (l.kind == AK_VEC) {
        sse = true;
      } else {
        for (u32 b = l.off / 8; b < (l.off + l.size + 7) / 8 && b < 2; b++)
          integers[b] = true;
      }
    x87 = extended && !sse && !integers[0] && !integers[1];
    return extended && !(integers[0] && integers[1]);
  }

  // System V AMD64 ABI 3.2.3: the bytes of an aggregate of the classes SSE, SSEUP..., one
  // vector and at most floats over its first eightbyte, which the unit's registers hold; else 0
  RIVR_NOINLINE u32 x64Vector(const AbiArg& a) const {
    bool whole = false;
    for (const AbiLeaf& l : a.leaves) {
      if (l.kind == AK_VEC ? l.off && l.off + l.size > 8 : l.kind != AK_FLOAT || l.off + l.size > 8)
        return 0;
      whole |= l.kind == AK_VEC && l.size == a.size;
    }
    return whole && a.size > 8 && (a.size == 16 || !a.dots) && M.vec.casts && a.size <= M.vec.maxBytes() ? a.size : 0;
  }
  static bool bareVector(const AbiArg& a) { return a.leaves.n == 1 && a.leaves[0].kind == AK_VEC && a.leaves[0].field; }
  RIVR_NOINLINE void vecStack(u32 n, AbiPart& p) {
    p.pieces.push(piece(IT_VF64, (u8)n, false, 0));
    stackSlot(n, true);
    sig.locs.back().vec = (u8)n;
  }
  // x86-64 eightbyte classes: SSE when only floats are in it, a float when
  // nothing follows one at its start
  RIVR_NOINLINE void x64Classes(const AbiArg& a, AbiPart& p, u32& ni, u32& nf) {
    ni = nf = 0;
    if (u32 n = x64Vector(a)) {
      p.pieces.push(piece(IT_VF64, (u8)n, false, 0));
      nf = 1;
      return;
    }
    for (u32 e = 0; e < words(a.size); e++) {
      bool any = false, intg = M.softFloat;
      u32 bytes = 0, first = ~0u;
      for (const AbiLeaf& l : a.leaves) {
        if (l.kind == AK_VEC && l.off < 8 * e + 8 && l.off + l.size > 8 * e) {
          any = true;
          bytes = 8;
          continue;
        }
        if (l.off < 8 * e || l.off >= 8 * e + 8)
          continue;
        any = true;
        intg |= l.kind != AK_FLOAT;
        if (l.off + l.size - 8 * e > bytes)
          bytes = l.off + l.size - 8 * e;
        if (l.off < first)
          first = l.off;
      }
      // padding alone is NO_CLASS and takes no register
      if (!any)
        continue;
      if (intg) {
        p.pieces.push(piece(IT_W, 8, false, 8 * e));
        ni++;
        continue;
      }
      p.pieces.push(piece(bytes <= 4 && first == 8 * e ? (u8)IT_F32 : (u8)IT_F64, bytes <= 4 && first == 8 * e ? 4 : 8, false, 8 * e));
      nf++;
    }
  }
  // RISC-V: one float field, two floats, or a float and an integer (a
  // bit-field is one); never with a pointer, vector or union
  RIVR_NOINLINE bool riscvFlat(const AbiArg& a, AbiPart& p, u32 gfree, u32 ffree) {
    u32 n = 0, nf = 0, xlen = M.wordBits / 8;
    if (a.unions || a.dots || a.zeros == 2)
      return false;
    for (const AbiLeaf& l : a.leaves) {
      if (l.kind == AK_PTR || l.kind >= AK_VEC || l.size > (l.kind == AK_FLOAT ? flen() : xlen))
        return false;
      n += l.begins;
      nf += l.kind == AK_FLOAT;
    }
    if (n > 2 || !nf || nf > ffree || n - nf > gfree)
      return false;
    for (const AbiLeaf& l : a.leaves)
      if (l.kind == AK_FLOAT)
        p.pieces.push(piece(floatTy(l.size), l.size, false, l.off));
      else if (l.begins)
        p.pieces.push(piece(IT_W, l.size, l.kind == AK_INT, l.off));
      else if (AbiPiece& x = p.pieces.back(); l.off >= x.off + x.size) {
        x.size *= 2;
        if (x.off + x.size > a.size || x.size > xlen) {
          p.pieces.clear();
          return false;
        }
      }
    return true;
  }

  // the largest float in a float register of the RISC-V ABIs (ABI_FLEN)
  u32 flen() const { return M.cc == CC_ILP32 ? 0 : M.cc == CC_ILP32F ? 4
                                                                     : 8; }
  // RV32: n words in the next integer registers, the rest on the stack,
  // aligned to the size there
  RIVR_NOINLINE void ilp32Words(u32 n, u32 align) {
    if (g >= 8)
      st = (u32)alignUp(st, align);
    for (u32 k = 0; k < n; k++)
      if (g < 8)
        place(false);
      else
        stackSlot(4, false);
  }
  // a scalar; floats without a float register as the integer of their bits
  RIVR_NOINLINE void ilp32(u8 t, AbiPiece& x) {
    bool wide = t == IT_I64 || t == IT_F64;
    u32 size = wide ? 8 : 4;
    if (isFloatTy(t) && size <= flen() && (fr < 8 || g >= 8)) {
      if (fr < 8) {
        place(true);
        return;
      }
      st = (u32)alignUp(st, size);
      stackSlot(size, true);
      return;
    }
    if (isFloatTy(t))
      x.ty = wide ? (u8)IT_I64 : (u8)IT_W;
    ilp32Words(size / 4, size);
  }

  // System V AMD64 ABI 3.2.3: an aggregate with unaligned fields is MEMORY
  static bool x64Unaligned(const AbiArg& a) {
    for (const AbiLeaf& l : a.leaves)
      if (l.off % l.size || l.kind == AK_MEMORY)
        return true;
    return false;
  }

  // --- parameters ---

  // a long double in halves where it is not passed as an aggregate of its size
  bool extended(const AbiArg& a, AbiPart& p) {
    if (M.cc == CC_ALPHA) {  // a record of one and _Complex too (GCC's modes)
      indirect(p);
      return true;
    }
    if (M.cc != CC_N64 && M.cc != CC_PPC32)
      return false;
    evenSlot(a);
    if (M.cc == CC_PPC32 && fr >= 7)
      fr = 8;
    if (a.dots)
      imageWords(a, p);
    else
      floatPieces(2, 8, p);
    for (u32 k = 0; k < 2; k++)
      if (M.cc == CC_N64)
        slot(dw++, 8, !a.dots, -64, 8);
      else
        ppc32(IT_F64);
    return true;
  }

  // SH-4: the floats of size s whose mode gcc gives the aggregate, one or a _Complex' two;
  // none where it is aligned less (STRICT_ALIGNMENT)
  u32 sh4Floats(const AbiArg& a, u32& s) {
    if (a.modeless || a.unions || a.align < 4)
      return 0;
    u32 n = homogeneous(a, 2, s);
    return n == 2 && !a.complex && !(a.leaves[0].in & 4) ? 0 : n;
  }

  // the parts of a _Complex as two arguments
  RIVR_NOINLINE bool complexParts(const AbiArg& a, AbiPart& p) {
    const AbiLeaf& l = a.leaves[0];
    if (a.leaves.n != 2 || l.size > 8 || (M.cc == CC_N64 && (l.kind != AK_FLOAT || l.size != 4)))
      return false;
    for (u32 k = 0; k < 2; k++) {
      scalar(a.dots || l.kind != AK_FLOAT ? (u8)IT_W : floatTy(l.size), p);
      p.pieces.back().size = l.size;
      p.pieces.back().sign = l.kind == AK_INT || (M.cc == CC_ALPHA && l.size == 4);  // (its registers hold 32 bits sign-extended)
      p.pieces.back().off = l.size * k;
    }
    return true;
  }

  RIVR_NOINLINE void param(const AbiArg& a, AbiPart& p) {
    if (M.cc == CC_AVR32)
      full = a.dots;
    if (a.count) {
      p.pieces.push(piece(IT_W, 8, false, 0));
      loc(sig.locs, false, false, 6, 0);
      return;
    }
    if (a.ty != IT_VOID) {
      csize = a.size;
      scalar(a.ty, p);
      return;
    }
    if ((a.extended || (M.cc == CC_ALPHA && !a.unions && (a.leaves.n == 1 || a.complex) && a.leaves[0].size == 16)) && extended(a, p))
      return;
    switch (M.cc) {
    // 1, 2, 4 or 8 bytes in an integer register, others as a pointer to a copy
    case CC_MS_X64:
      if (a.size > 8 || (a.size & (a.size - 1))) {
        indirect(p);
        return;
      }
      if (a.size) {
        p.pieces.push(piece(IT_W, (u8)a.size, false, 0));
        place(false);
      }
      return;
    case CC_SYSV_X64: {
      u32 ni = 0, nf = 0;
      bool x87;
      bool memory = !x64Vector(a) && (a.size > 16 || x64Unaligned(a) || x64Extended(a, x87));
      if (!memory)
        x64Classes(a, p, ni, nf);
      if (memory || g + ni > 6 || fr + nf > 8) {
        p.pieces.clear();
        if (a.align > 8)
          st = (u32)alignUp(st, a.align);
        sig.stackAlign = std::max(sig.stackAlign, a.align);
        if (u32 n = x64Vector(a)) {
          vecStack(n, p);
          return;
        }
        imageWords(a, p);
        for (u32 k = 0; k < p.pieces.n; k++)
          stackSlot(8, false);
        return;
      }
      for (AbiPiece& x : p.pieces) {
        place(isFloatTy(x.ty) || isVecTy(x.ty));
        sig.locs.back().vec = isVecTy(x.ty) ? x.size : 0;
      }
      return;
    }
    case CC_AAPCS64: {
      u32 s;
      if (u32 n = homogeneous(a, 4, s)) {
        if (vecPieces(a, n, s, p)) {
          if (fr + n > 8) {
            fr = 8;
            if (a.natAlign >= 16)
              st = (u32)alignUp(st, 16);
          }
          for (u32 k = 0; k < n; k++) {
            if (fr < 8)
              place(true);
            else
              stackSlot(16, true);
            sig.locs.back().vec = 16;
          }
          return;
        }
        if (fr + n <= 8 && s == 16) {
          quadPieces(n, p, sig.locs, fr);
          return;
        }
        if (fr + n <= 8) {
          floatPieces(n, s, p);
          for (u32 k = 0; k < n; k++)
            place(true);
          return;
        }
        fr = 8;
        imageWords(a, p);
        if (a.natAlign >= 16)
          st = (u32)alignUp(st, 16);
        for (u32 k = 0; k < p.pieces.n; k++)
          stackSlot(8, false);
        return;
      }
      if (a.size > 16) {
        indirect(p);
        return;
      }
      imageWords(a, p);
      if (a.natAlign >= 16)
        g = (g + 1) & ~1u;
      if (g + p.pieces.n <= 8) {
        for (u32 k = 0; k < p.pieces.n; k++)
          place(false);
        return;
      }
      g = 8;
      if (a.natAlign >= 16)
        st = (u32)alignUp(st, 16);
      for (u32 k = 0; k < p.pieces.n; k++)
        stackSlot(8, false);
      return;
    }
    case CC_LP64D:
    case CC_ILP32D:
    case CC_ILP32F:
    case CC_ILP32:
      if (riscvFlat(a, p, 8 - (g < 8 ? g : 8), 8 - (fr < 8 ? fr : 8))) {
        for (AbiPiece& x : p.pieces)
          place(isFloatTy(x.ty));
        return;
      }
      if (a.size > M.wordBits / 4) {
        indirect(p);
        return;
      }
      if (M.wordBits == 32) {
        imageWords(a, p, 4);
        ilp32Words(p.pieces.n, a.align < 8 ? 4 : 8);
        return;
      }
      imageWords(a, p);
      if (a.dots && a.align >= 16)
        g += g & 1;
      if (g >= 8 && a.align >= 16)
        st = (u32)alignUp(st, 16);
      for (u32 k = 0; k < p.pieces.n; k++)
        place(false);
      return;
    case CC_ELFV2: {
      if (a.complex && complexParts(a, p))
        return;
      if (a.size > 16 && a.leaves.n == 1 && a.leaves[0].kind == AK_MEMORY && a.leaves[0].field) {  // (as GCC)
        indirect(p);
        return;
      }
      u32 s, n = a.dots ? 0 : homogeneous(a, 8, s);
      if (n && a.leaves[0].kind == AK_VEC) {
        // v2 to v13, each with its two doublewords
        evenSlot(a);
        if (vecPieces(a, n, s, p))
          for (u32 k = 0; k < n; k++, dw += 2) {
            const bool stack = vr >= 12;
            loc(sig.locs, stack, true, stack ? 0 : vr++, stack ? (i32)(32 + 8 * dw) : 0);
            sig.locs.back().vec = 16;
          }
        if (p.pieces.n)
          return;
        n = 0;
      }
      if (!a.complex && !n)
        evenSlot(a);
      if (n) {
        // members beyond f13 in their doubleword's integer register (before a
        // float that shares it) or on the stack, right-justified below one
        u32 nf = std::min(n, 13 - fr), pad = M.bigEndian && a.size < 8 ? 8 - a.size : 0;
        for (u32 k = nf * s / 8; nf < n && k < words(a.size) && dw + k < 8; k++) {
          p.pieces.push(imageWord(a, k));
          loc(sig.locs, false, false, dw + k, 0);
        }
        for (u32 k = 0; k < n; k++) {
          if (k >= nf && dw + k * s / 8 < 8)
            continue;
          p.pieces.push(piece(floatTy(s), (u8)s, false, k * s));
          if (k < nf)
            loc(sig.locs, false, true, fr++, 0);
          else {
            loc(sig.locs, true, true, 0, (i32)(32 + 8 * dw + pad + k * s));
            sig.locs.back().single = s == 4;
          }
        }
        dw += words(a.size);
        return;
      }
      imageWords(a, p);
      for (u32 k = 0; k < p.pieces.n; k++) {
        if (dw < 8)
          loc(sig.locs, false, false, dw, 0);
        else
          loc(sig.locs, true, false, 0, (i32)(32 + 8 * dw));
        dw++;
      }
      return;
    }
    case CC_IA64: {
      evenSlot(a);
      // floats while there are float registers and slots, the words of the
      // others in their slots, a single from the middle of one in the low half
      u32 s = 0, off = 0;
      for (u32 n = a.dots ? 0 : homogeneous(a, 8, s); off < n * s && fr < 8 && dw + off / 8 < 8; off += s) {
        p.pieces.push(piece(floatTy(s), (u8)s, false, off));
        loc(sig.locs, false, true, fr++, 0);
      }
      for (; off < a.size; off = (off / 8 + 1) * 8) {
        p.pieces.push(piece(IT_W, off % 8 ? 4 : 8, false, off));
        slot(dw + off / 8, 8, false, -64, 8);
      }
      dw += words(a.size);
      return;
    }
    case CC_AAPCS32: {
      u32 s, n = base32() ? 0 : homogeneous(a, 4, s);
      if (n) {
        i32 r = vfpAlloc(n, s);
        vfpUnits(n, s);
        floatPieces(n, s, p);
        u32 w = (s + 3) / 4;
        for (u32 k = 0; k < n; k++) {
          if (r >= 0) {
            vfpLoc(sig.locs, (u32)r + k * w, s);
            continue;
          }
          if (!k)
            st = (u32)alignUp(st, a.natAlign >= 8 ? 8 : 4);
          loc(sig.locs, true, true, 0, (i32)st);
          sig.locs.back().single = s <= 4;
          st += s;
        }
        return;
      }
      imageWords(a, p, 4);
      aapcsCore(p.pieces.n, a.natAlign >= 8);
      return;
    }
    case CC_ALPHA: {
      u32 s;
      // GCC: a structure of one float or _Complex float in '...' by reference
      if (a.dots && !a.complex && !a.unions && homogeneous(a, 2, s) && s == 4 && a.align >= 4 && a.size == (a.leaves[0].in & 4 ? 8 : 4)) {
        indirect(p);
        return;
      }
      // _Complex as two scalars, structures as their words
      if (a.complex && complexParts(a, p))
        return;
      imageWords(a, p);
      for (u32 k = 0; k < p.pieces.n; k++)
        slot(dw++, 6, false, -48, 8);
      return;
    }
    case CC_O32: {
      // the memory image's words, an 8-byte aligned aggregate at an even one
      dw = (u32)alignUp(dw, a.align >= 8 ? 2 : 1);
      gpr = true;
      imageWords(a, p, 4);
      for (u32 k = 0; k < p.pieces.n; k++)
        slot(dw++, 4, false, 0, 4);
      return;
    }
    case CC_PPC32: {
      if (!a.complex) {
        indirect(p);
        return;
      }
      // _Complex in the general registers or on the stack as a whole (GCC),
      // two words aligned as a 64-bit integer
      imageWords(a, p, 4);
      u32 n = p.pieces.n;
      if (n == 2) {
        g += g & 1;
        if (g + n > 8)
          st = (u32)alignUp(st, 8);
      }
      if (g + n > 8)
        g = 8;
      for (u32 k = 0; k < n; k++)
        ppc32(IT_W);
      return;
    }
    case CC_N64: {
      // doubles filling a doubleword in the float register of their slot
      evenSlot(a);
      const bool split = a.dots || (a.complex && a.size == 8 && dw >= 7);  // GCC: a _Complex float's memory
      if (!split && a.complex && complexParts(a, p))
        return;
      for (u32 k = 0; k < words(a.size); k++) {
        bool d = false;
        for (const AbiLeaf& l : a.leaves)  // (a long double's halves only in a _Complex)
          d |= l.field && !(l.in & 2) && l.kind == AK_FLOAT && (l.size == 8 || a.complex) && !split && !(l.off % 8) && l.off <= 8 * k && 8 * k < l.off + l.size;
        p.pieces.push(d ? piece(IT_F64, 8, false, 8 * k) : imageWord(a, k));
        slot(dw++, 8, d, -64, 8);
      }
      return;
    }
    case CC_SPARC64:
      if (a.size > 16) {
        indirect(p);
        return;
      }
      evenSlot(a);
      if (a.dots) {
        imageWords(a, p);
        for (u32 k = 0; k < p.pieces.n; k++)
          slot(dw + k, 6, false, 128, 8);
      } else
        sparc64Agg(a, p, dw, 16, true);
      dw += words(a.size);
      return;
    case CC_M68K:
      imageWords(a, p, 4);
      for (u32 k = 0; k < p.pieces.n; k++)
        stackSlot(4, false);
      return;
    // PA-RISC 32-bit: up to 8 bytes right-justified in a word or an
    // aligned word pair, larger ones by reference
    case CC_PA32: {
      if (!a.size || a.size > 8) {
        indirect(p);
        return;
      }
      u32 n = a.size > 4 ? 8 : 4;
      AbiPiece x = piece(n == 8 ? (u8)IT_I64 : (u8)IT_W, (u8)n, false, 0);
      x.shift = (u8)(8 * (n - a.size));
      p.pieces.push(x);
      pa32(x.ty);
      return;
    }
    case CC_SH4: {
      u32 s;
      if (u32 n = sh4Floats(a, s)) {
        floatPieces(n, s, p);
        n == 1 ? sh4Float(s == 4) : sh4Complex(s == 4);
        return;
      }
      imageWords(a, p, 4);
      sh4Words(p.pieces.n);
      return;
    }
    // the memory image, aligned to at least a word and at most 16 bytes
    case CC_I860: {
      st = (u32)alignUp(st, a.align < 4 ? 4 : a.align > 16 ? 16
                                                           : a.align);
      imageWords(a, p, 4);
      for (u32 k = 0; k < p.pieces.n; k++)
        stackSlot(4, false);
      return;
    }
    // PA-RISC 64-bit: the doublewords in the integer slots, more than one
    // from an even slot
    case CC_PA64:
      if (!a.size) {
        indirect(p);
        return;
      }
      imageWords(a, p);
      if (p.pieces.n > 1)
        dw += dw & 1;
      for (u32 k = 0; k < p.pieces.n; k++)
        slot(dw++, 8, false, 0, 8);
      return;
    case CC_AVR:
      avrImage(a.size, p);
      avr(a.size);
      return;
    // System V i386 (GCC): three vectors in xmm0-xmm2, others and those in aggregates aligned.
    // Microsoft: others, those in aggregates and what an attribute aligns above its fields by
    // reference; a name counts their sizes
    case CC_I386: {
      const u32 n = bareVector(a) ? x64Vector(a) : 0;
      if (n && !variadic && fr < 3) {
        p.pieces.push(piece(IT_VF64, (u8)n, false, 0));
        loc(sig.locs, false, true, fr++, 0);
        sig.locs.back().vec = (u8)n;
        elsewhere += n;
        return;
      }
      if (M.pe && !variadic && (a.vectors || a.raised)) {
        indirect(p);
        if (a.size > 4)
          elsewhere += (u32)alignUp(a.size, 4) - 4;
        return;
      }
      if (a.vectors && !M.pe) {
        st = (u32)alignUp(st, a.align);
        sig.stackAlign = std::max(sig.stackAlign, a.align);
      }
      if (n) {
        vecStack(n, p);
        return;
      }
      imageWords(a, p, 4);
      for (u32 k = 0; k < p.pieces.n; k++)
        stackSlot(4, false);
      return;
    }
    case CC_BFIN:
      imageWords(a, p, 4, true);
      for (u32 k = 0; k < p.pieces.n; k++)
        slot(g++, 3, false, 0, 4);
      return;
    // GCC's modes: 1, 2 (aligned), 4 or 8 bytes as an integer, others on the stack
    case CC_AVR32:
      if (avr32Mode(a, p))
        avr32(sig.locs, p.pieces[0].ty);
      else {
        imageWords(a, p, 4);
        for (u32 k = 0; k < p.pieces.n; k++)
          stackSlot(4, false);
      }
      return;
    case CC_BPF:
      if (!a.size || a.size > 8) {
        indirect(p);
        return;
      }
      p.pieces.push(piece(IT_W, (u8)a.size, false, 0));
      place(false);
      return;
    default:  // CC_PPC32, CC_SPARC32
      indirect(p);
      return;
    }
  }
  // AAPCS32 with the VFP variant: the s registers s0-s15 taken so far
  // (d0-d7 their pairs), back-filled; a candidate that finds no room takes
  // all of them and goes on the stack (rules C.1, C.2)
  u32 vfp = 0;
  RIVR_NOINLINE i32 vfpAlloc(u32 n, u32 s) {
    u32 w = (s + 3) / 4, mask = (1u << (n * w)) - 1;
    for (u32 r = 0; r + n * w <= 16; r += w)
      if (!(vfp & mask << r)) {
        vfp |= mask << r;
        return (i32)r;
      }
    vfp = 0xffff;
    return -1;
  }
  // AVR32: r12-r8 (0-4) taken so far in vfp, 8 bytes in r11:r10 or r9:r8
  // (the high word first), and later words in those left free, else on the stack
  RIVR_NOINLINE void avr32(Vec<ArgLoc>& out, u8 ty) {
    u32 two = ty == IT_I64, mask = 1 | two << 1, r = two;
    while (r < 5 && (full || vfp >> r & mask))
      r += 1 + two;
    bool stack = r >= 5;
    vfp |= mask << r;
    if (two)
      loc(out, stack, false, stack ? 0 : r + 1, stack ? (i32)st + 4 : 0);
    loc(out, stack, false, stack ? 0 : r, stack ? (i32)st : 0);
    st += stack ? 4 + 4 * two : 0;
  }
  // an aggregate GCC has an integer mode for
  static bool avr32Mode(const AbiArg& a, AbiPart& p) {
    if (a.size != 1 && !(a.size == 2 && a.align >= 2) && a.size != 4 && a.size != 8)
      return false;
    p.pieces.push(piece(a.size == 8 ? (u8)IT_I64 : (u8)IT_W, (u8)a.size, false, 0));
    return true;
  }
  // a vector of 16 bytes is two d registers
  static void vfpUnits(u32& n, u32& s) {
    if (s == 16)
      n *= 2, s = 8;
  }
  // a float location: reg is the s register (of a double the even one)
  RIVR_NOINLINE void vfpLoc(Vec<ArgLoc>& out, u32 r, u32 s) {
    loc(out, false, true, r, 0);
    out.back().single = s <= 4;
  }
  // n words in r0-r3 from the NCRN (an even one for 8-byte alignment),
  // split with the stack while nothing is on it, else on the stack (C.3-C.8)
  RIVR_NOINLINE void aapcsCore(u32 n, bool align8) {
    if (align8)
      g += g & 1;
    if (g + n <= 4) {
      for (u32 k = 0; k < n; k++)
        loc(sig.locs, false, false, g++, 0);
      return;
    }
    u32 k = 0;
    if (g < 4 && !st)
      for (; g < 4; k++)
        loc(sig.locs, false, false, g++, 0);
    g = 4;
    if (align8 && !k)
      st = (u32)alignUp(st, 8);
    for (; k < n; k++) {
      loc(sig.locs, true, false, 0, (i32)st);
      st += 4;
    }
  }
  u8 asInt(u8 t) const { return !base32() || !isFloatTy(t) ? t : t == IT_F64 ? (u8)IT_I64
                                                                             : (u8)IT_W; }
  RIVR_NOINLINE void aapcs32(u8 t) {
    if (!isFloatTy(t)) {
      aapcsCore(t == IT_I64 ? 2 : 1, t == IT_I64);
      return;
    }
    u32 s = t == IT_F32 || t == IT_F16 ? 4 : 8;
    i32 r = vfpAlloc(1, s);
    if (r >= 0) {
      vfpLoc(sig.locs, (u32)r, s);
      return;
    }
    st = (u32)alignUp(st, s);
    loc(sig.locs, true, true, 0, (i32)st);
    sig.locs.back().single = s == 4;
    st += s;
  }
  // o32 scalars: up to two leading floats in f12 and f14 (reg 0 and 2), the
  // others in their words; 64-bit values in an aligned pair, in memory order
  RIVR_NOINLINE void o32(u8 t, AbiPiece& x) {
    bool fp = isFloatTy(t), wide = t == IT_I64 || t == IT_F64;
    if (wide)
      dw = (u32)alignUp(dw, 2);
    if (fp && !gpr && fr < 2) {
      loc(sig.locs, false, true, 2 * fr++, 0);
      dw += wide ? 2 : 1;
      return;
    }
    gpr = true;
    if (fp && dw < 4)
      x.ty = wide ? (u8)IT_I64 : (u8)IT_W;
    if (x.ty != IT_I64) {
      u32 k = dw++;
      slot(k, 4, fp && k >= 4, 0, 4);
      dw += x.ty == IT_F64;
      return;
    }
    u32 lo = M.bigEndian ? 1 : 0;
    if (dw < 4) {
      loc(sig.locs, false, false, dw + lo, 0);
      loc(sig.locs, false, false, dw + 1 - lo, 0);
    } else {
      loc(sig.locs, true, false, 0, (i32)(4 * (dw + lo)));
      loc(sig.locs, true, false, 0, (i32)(4 * (dw + 1 - lo)));
    }
    dw += 2;
  }
  // SPARC V9: a float field of a struct (not within an array or union)
  // in the float register of its offset in slots below 16; the words with
  // any other data, or past those slots, in the integer slots; slot s0 on
  // (results from 0, none on the stack); integer words first, the float
  // fields stored over them
  static bool sparcFloat(const AbiLeaf& l) { return l.kind == AK_FLOAT && l.size >= 4 && !(l.in & (1 | 2 | 8)) && !(l.off % l.size); }
  RIVR_NOINLINE void sparc64Agg(const AbiArg& a, AbiPart& p, u32 s0, u32 fpSlots, bool arg) {
    u32 n = words(a.size);
    for (u32 k = 0; k < n; k++) {
      bool any = false;
      for (const AbiLeaf& l : a.leaves)
        if (l.off < 8 * k + 8 && l.off + l.size > 8 * k)
          any |= !sparcFloat(l) || s0 + k >= fpSlots;
      if (!any)
        continue;
      p.pieces.push(piece(IT_W, 8, false, 8 * k));
      if (arg)
        slot(s0 + k, 6, false, 128, 8);
    }
    for (const AbiLeaf& l : a.leaves) {
      if (!sparcFloat(l) || s0 + l.off / 8 >= fpSlots)
        continue;
      p.pieces.push(piece(floatTy(l.size), l.size, false, l.off));
      if (arg)
        loc(sig.locs, false, true, 2 * s0 + l.off / 4, 0);
    }
  }
  // m68k: words, singles and doubles on the stack in 4-byte steps, a
  // 64-bit pair high word first (two locations, low word first)
  RIVR_NOINLINE void m68k(u8 t) {
    if (t == IT_I64) {
      loc(sig.locs, true, false, 0, (i32)st + 4);
      loc(sig.locs, true, false, 0, (i32)st);
      st += 8;
      return;
    }
    loc(sig.locs, true, isFloatTy(t), 0, (i32)st);
    st += t == IT_F128 ? 12 : t == IT_F64 ? 8
                                          : 4;
  }
  // SH-4: n words in r4 + g on, all of them, else on the stack (a later
  // argument may still take the registers left); reg is the register
  RIVR_NOINLINE void sh4Words(u32 n) {
    if (g + n <= 4) {
      for (u32 k = 0; k < n; k++)
        loc(sig.locs, false, false, 4 + g++, 0);
      return;
    }
    for (u32 k = 0; k < n; k++) {
      loc(sig.locs, true, false, 0, (i32)st);
      st += 4;
    }
  }
  // SH-4 floats, fr counts singles: a single in fr4 + (fr ^ 1), a double in
  // the next even pair (sh_round_reg while below fr12), else on the stack
  RIVR_NOINLINE void sh4Float(bool single) {
    if (single && fr < 8) {
      loc(sig.locs, false, true, 4 + (fr++ ^ 1), 0);
      sig.locs.back().single = true;
      return;
    }
    u32 r = fr < 8 ? fr + (fr & 1) : fr;
    if (!single && r + 2 <= 8) {
      loc(sig.locs, false, true, 4 + r, 0);
      fr = r + 2;
      return;
    }
    loc(sig.locs, true, true, 0, (i32)st);
    sig.locs.back().single = single;
    st += single ? 4 : 8;
  }
  // both parts of a complex number there, singles from an even fr on in order
  RIVR_NOINLINE void sh4Complex(bool single) {
    const u32 at = single ? fr : (u32)alignUp(fr, 2), n = single ? 1 : 2;
    const bool regs = at + 2 * n <= 8;
    for (u32 k = 0; k < 2; k++) {
      if (regs)
        loc(sig.locs, false, true, 4 + (single && (at & 1) ? (at + k) ^ 1 : at + n * k), 0);
      else
        loc(sig.locs, true, true, 0, (i32)st);
      sig.locs.back().single = single;
      st += regs ? 0 : 4 * n;
    }
    if (regs)
      fr = at + 2 * n;
  }
  // i860: n words in the class's next registers (f8-f15 by words, doubles
  // even), else on the stack aligned to the size; a pair low word first
  RIVR_NOINLINE void i860(u8 t) {
    bool fp = isFloatTy(t);
    u32 n = t == IT_I64 || t == IT_F64 ? 2 : 1, &c = fp ? fr : g;
    u32 at = fp ? (u32)alignUp(c, n) : c;
    c = at + n;
    if (at + n <= (fp ? 8u : 12u)) {
      for (u32 k = 0; k < (fp ? 1 : n); k++)
        loc(sig.locs, false, fp, at + k, 0);
      return;
    }
    st = (u32)alignUp(st, 4 * n);
    for (u32 k = 0; k < (fp ? 1 : n); k++)
      loc(sig.locs, true, fp, 0, (i32)st + 4 * k);
    st += 4 * n;
  }
  // AVR: the memory image in words of two bytes, the last one partial
  RIVR_NOINLINE void avrImage(u32 size, AbiPart& p) {
    for (u32 k = 0; k < size; k += 2)
      p.pieces.push(piece(IT_W, size - k >= 2 ? 2 : 1, false, k));
  }
  // AVR: size bytes in a word per register pair, low first, from r(26 - g
  // - size rounded up) of the 18 argument bytes r8-r25; else on the stack
  RIVR_NOINLINE void avr(u32 size) {
    u32 n = (size + 1) & ~1u;
    if (!full && g + n <= 18) {
      for (u32 k = 0; k < n / 2; k++)
        loc(sig.locs, false, false, (26 - g - n) / 2 + k, 0);
      g += n;
      full = g == 18;
      return;
    }
    full = true;
    for (u32 k = 0; k < size; k += 2) {
      loc(sig.locs, true, false, 0, (i32)(st + k));
      sig.locs.back().byte = size - k == 1;
    }
    st += size;
  }
  // a pointer to a copy
  RIVR_NOINLINE void indirect(AbiPart& p) {
    p.indirect = true;
    scalar(IT_W, p);
  }
  // the next register of a class, else a stack word
  RIVR_NOINLINE void place(bool fp) {
    // Choose the integer register number before softFloatSigs lowers the type.
    if (M.cc == CC_SYSV_X64 && M.softFloat)
      fp = false;
    // Microsoft x64: an argument's position selects the register of either class
    if (M.cc == CC_MS_X64) {
      if (g < ngpr())
        loc(sig.locs, false, fp, g++, 0);
      else
        stackSlot(8, fp);
      return;
    }
    if (fp ? fr < nfpr() : g < ngpr()) {
      loc(sig.locs, false, fp, fp ? fr++ : g++, 0);
      return;
    }
    stackSlot(8, fp);
  }
  RIVR_NOINLINE void scalar(u8 ty, AbiPart& p) {
    bool fp = isFloatTy(ty);
    AbiPiece x = piece(ty, ty == IT_F16 ? 2 : ty == IT_F32 ? 4
                                                           : 8,
                       false, 0);
    if (M.cc == CC_SYSV_X64 && ty == IT_F128) {
      p.pieces.push(piece(ty, 16, false, 0));
      st = (u32)alignUp(st, 16);
      stackSlot(16, true);
      return;
    }
    switch (M.cc) {
    case CC_LP64D:
      // floats past the float registers take integer registers
      if (fp && fr >= 8 && g < 8) {
        x.ty = IT_W;
        p.pieces.push(x);
        place(false);
        return;
      }
      p.pieces.push(x);
      place(fp);
      return;
    case CC_ILP32D:
    case CC_ILP32F:
    case CC_ILP32:
      ilp32(ty, x);
      p.pieces.push(x);
      return;
    case CC_ELFV2:
      // after f13 (used up by singles of aggregates) in their doubleword's register
      if (fp && fr >= 13 && dw < 8) {
        x.ty = IT_W;
        fp = false;
      }
      p.pieces.push(x);
      if (fp ? fr < 13 : dw < 8)
        loc(sig.locs, false, fp, fp ? fr++ : dw, 0);
      else {
        loc(sig.locs, true, fp, 0, (i32)(32 + 8 * dw + (M.bigEndian && ty == IT_F32 ? 4 : 0)));
        sig.locs.back().single = ty == IT_F32;
      }
      dw++;
      return;
    case CC_PPC32:
      p.pieces.push(x);
      ppc32(ty);
      return;
    case CC_M68K:
      if (fp && M.softFloat)
        x.ty = ty == IT_F64 ? (u8)IT_I64 : (u8)IT_W;
      p.pieces.push(x);
      m68k(x.ty);
      return;
    case CC_SH4:
      p.pieces.push(x);
      if (fp)
        sh4Float(ty == IT_F32 || ty == IT_F16);
      else
        sh4Words(ty == IT_I64 ? 2 : 1);
      return;
    case CC_I860:
      p.pieces.push(x);
      i860(ty);
      return;
    // a pair low word first, doubles at 4-byte alignment
    case CC_I386:
      p.pieces.push(x);
      for (u32 k = 0; k < (ty == IT_I64 ? 2u : 1u); k++)
        loc(sig.locs, true, fp, 0, (i32)st + 4 * k);
      st += ty == IT_F128 ? 12 : ty == IT_I64 || ty == IT_F64 ? 8
                                                              : 4;
      return;
    case CC_BFIN:
      if (fp)
        x.ty = ty == IT_F32 || ty == IT_F16 ? (u8)IT_W : (u8)IT_I64;
      p.pieces.push(x);
      if (x.ty == IT_I64) {
        slot(g, 3, false, 0, 4);
        slot(g + 1, 3, false, 0, 4);
        g += 2;
      } else
        slot(g++, 3, false, 0, 4);
      return;
    case CC_AVR32:
      if (fp)
        x.ty = ty == IT_F32 || ty == IT_F16 ? (u8)IT_W : (u8)IT_I64;
      p.pieces.push(x);
      avr32(sig.locs, x.ty);
      return;
    case CC_BPF:
      if (fp)
        x.ty = IT_W;
      p.pieces.push(x);
      place(false);
      return;
    case CC_AVR: {
      p.pieces.push(x);
      u32 s = csize ? csize : ty == IT_I64 || ty == IT_F64 ? 8
                          : ty == IT_I32 || ty == IT_F32   ? 4
                                                           : 2;
      csize = 0;
      avr(s);
      return;
    }
    case CC_IA64:
      // after f15 (used up by singles of aggregates) in their slot's register
      if (fp && fr >= 8 && dw < 8) {
        x.ty = IT_W;
        fp = false;
      }
      p.pieces.push(x);
      slot(dw, 8, fp, -64, 8, fp && dw < 8 ? fr++ : dw);
      dw++;
      return;
    case CC_AAPCS32:
      x.ty = asInt(ty);
      p.pieces.push(x);
      aapcs32(x.ty);
      return;
    case CC_ALPHA:
      p.pieces.push(x);
      slot(dw++, 6, fp, -48, 8);
      return;
    case CC_O32:
      if (ty == IT_W || ty == IT_F32)
        x.size = 4;
      o32(ty, x);
      p.pieces.push(x);
      return;
    case CC_N64:
      p.pieces.push(x);
      slot(dw++, 8, fp, -64, 8);
      return;
    // floats as their bits, 64-bit pairs high word first
    case CC_SPARC32:
      if (fp)
        x.ty = ty == IT_F32 || ty == IT_F16 ? (u8)IT_W : (u8)IT_I64;
      p.pieces.push(x);
      if (x.ty == IT_I64) {
        slot(g + 1, 6, false, 68, 4);
        slot(g, 6, false, 68, 4);
        g += 2;
      } else
        slot(g++, 6, false, 68, 4);
      return;
    // singles right-justified in their slot, %f2s+1
    case CC_SPARC64: {
      p.pieces.push(x);
      u32 s = dw++;
      if (!fp)
        slot(s, 6, false, 128, 8);
      else if (s < 16)
        loc(sig.locs, false, true, 2 * s + (ty == IT_F32 || ty == IT_F16), 0);
      else {
        loc(sig.locs, true, true, 0, (i32)(128 + 8 * s + (ty == IT_F32 || ty == IT_F16 ? 4 : 0)));
        sig.locs.back().single = ty == IT_F32 || ty == IT_F16;
      }
      return;
    }
    case CC_PA32:
      p.pieces.push(x);
      pa32(ty);
      return;
    // singles right-justified in a stack slot
    case CC_PA64:
      p.pieces.push(x);
      if (ty == IT_F32 && dw >= 8) {
        loc(sig.locs, true, true, 0, (i32)(8 * dw++ + 4));
        sig.locs.back().single = true;
        return;
      }
      slot(dw++, 8, fp, 0, 8);
      return;
    default:
      p.pieces.push(x);
      place(fp);
    }
  }
  // words in r3-r10, 64-bit pairs in an aligned register pair with the
  // high word first, floats in f1-f8; the rest at 8(r1), pairs and doubles
  // 8-byte aligned; a pair gives two locations, low word first
  RIVR_NOINLINE void ppc32(u8 t) {
    if (t == IT_I64) {
      g += g & 1;
      if (g + 1 < 8) {
        loc(sig.locs, false, false, g + 1, 0);
        loc(sig.locs, false, false, g, 0);
        g += 2;
      } else {
        g = 8;
        st = (u32)alignUp(st, 8);
        loc(sig.locs, true, false, 0, (i32)(8 + st + 4));
        loc(sig.locs, true, false, 0, (i32)(8 + st));
        st += 8;
      }
    } else if (isFloatTy(t)) {
      u32 sz = t == IT_F32 ? 4 : 8;
      if (fr < 8)
        loc(sig.locs, false, true, fr++, 0);
      else {
        st = (u32)alignUp(st, sz);
        loc(sig.locs, true, true, 0, (i32)(8 + st));
        st += sz;
      }
    } else if (g < 8) {
      loc(sig.locs, false, false, g++, 0);
    } else {
      loc(sig.locs, true, false, 0, (i32)(8 + st));
      st += 4;
    }
  }

  // PA-RISC 32-bit runtime: argument word k in r26-k, at -36-4k(sp) in
  // the caller's frame from k = 4 on (the stack grows upward); 64-bit
  // values in an even word pair (k, k+1), the low word in r26-k, doubles
  // in fr5 or fr7, singles in fr4+k; no back-filling
  RIVR_NOINLINE void pa32(u8 t) {
    bool fp = isFloatTy(t);
    if (t == IT_I64 || t == IT_F64) {
      g += g & 1;
      if (g + 1 < 4 && fp)
        loc(sig.locs, false, true, g + 1, 0);
      else if (g + 1 < 4) {
        loc(sig.locs, false, false, g, 0);
        loc(sig.locs, false, false, g + 1, 0);
      } else if (fp)
        loc(sig.locs, true, true, 0, -40 - 4 * (i32)g);
      else {
        loc(sig.locs, true, false, 0, -36 - 4 * (i32)g);
        loc(sig.locs, true, false, 0, -40 - 4 * (i32)g);
      }
      g += 2;
    } else {
      if (g < 4)
        loc(sig.locs, false, fp, g, 0);
      else
        loc(sig.locs, true, fp, 0, -36 - 4 * (i32)g);
      g++;
    }
  }

  // --- results ---

  // registers of a returned aggregate, false for memory (sret)
  RIVR_NOINLINE bool retAggregate(const AbiArg& a, AbiPart& p) {
    if (a.extended && (M.cc == CC_N64 || M.cc == CC_PPC32)) {
      floatPieces(2, 8, p);
      return true;
    }
    switch (M.cc) {
    case CC_SYSV_X64: {
      // class COMPLEX_X87: the parts in st(0) and st(1)
      if (a.complex && a.size == 32) {
        for (u32 k = 0; k < 2; k++)
          p.pieces.push(piece(IT_F128, 16, false, 16 * k));
        return true;
      }
      u32 ni, nf;
      if (x64Vector(a)) {
        x64Classes(a, p, ni, nf);
        return true;
      }
      if (a.size > 16 || x64Unaligned(a))
        return false;
      bool x87;
      if (x64Extended(a, x87)) {
        if (x87)
          p.pieces.push(piece(IT_F128, 16, false, 0));
        return x87;
      }
      x64Classes(a, p, ni, nf);
      return true;
    }
    // Microsoft: 1, 2, 4 or 8 bytes in rax, on i386 in eax and edx, there
    // elsewhere only _Complex
    case CC_MS_X64:
    case CC_I386:
      if (u32 n = bareVector(a) ? x64Vector(a) : 0) {
        p.pieces.push(piece(IT_VF64, (u8)n, false, 0));
        return true;
      }
      if ((M.cc == CC_I386 && !M.pe && !a.complex && !bareVector(a)) || !a.size || a.size > 8 || (a.size & (a.size - 1)))
        return false;
      imageWords(a, p, M.wordBits / 8, true);
      return true;
    case CC_AAPCS64:
    case CC_ELFV2:
    case CC_IA64: {
      u32 s;
      if (u32 n = homogeneous(a, M.cc == CC_AAPCS64 ? 4 : 8, s)) {
        if (vecPieces(a, n, s, p))
          return true;
        if (u32 r = 0; M.cc == CC_AAPCS64 && s == 16)
          quadPieces(n, p, sig.rets, r);
        else if (s == 16 && a.leaves[0].kind == AK_VEC)
          imageWords(a, p);
        else
          floatPieces(n, s, p);
        return true;
      }
      if (a.size > (M.cc == CC_IA64 ? 32u : 16u))
        return false;
      if (M.cc == CC_ELFV2 && a.complex) {  // the parts in r3 and r4
        for (const AbiLeaf& l : a.leaves)
          p.pieces.push(piece(IT_W, l.size, l.kind == AK_INT, l.off));
        return true;
      }
      imageWords(a, p);
      return true;
    }
    case CC_LP64D:
    case CC_ILP32D:
    case CC_ILP32F:
    case CC_ILP32:
      if (riscvFlat(a, p, 2, 2))
        return true;
      if (a.size > M.wordBits / 4)
        return false;
      imageWords(a, p, M.wordBits / 8);
      return true;
    // AAPCS32: up to four floats in s0-s3 or d0-d3, composites of a word in r0
    case CC_AAPCS32: {
      u32 s;
      if (u32 n = homogeneous(a, 4, s); n && !base32()) {
        vfpUnits(n, s);
        floatPieces(n, s, p);
        return true;
      } else if (n && bareVector(a)) {
        imageWords(a, p, 4);
        return true;
      }
      if (a.size > 4)
        return false;
      p.pieces.push(piece(IT_W, 4, false, 0));
      return true;
    }
    // one or two float fields in f0 and f2, else up to 16 bytes in v0, v1
    // (GCC and clang look at the struct's own fields only, as for arguments)
    case CC_N64: {
      if (a.size > 16)
        return false;
      bool fl = !a.unions && !a.empties && a.leaves.n && a.leaves.n <= 2;
      for (const AbiLeaf& l : a.leaves)
        fl &= l.kind == AK_FLOAT && l.field;
      if (!fl) {
        imageWords(a, p);
        return true;
      }
      if (a.leaves.n == 1 && a.leaves[0].size == 16) {
        floatPieces(2, 8, p);  // a long double, in f0 and f1 (GCC, not the f2 of the N64 ABI)
        return true;
      }
      for (const AbiLeaf& l : a.leaves)
        p.pieces.push(piece(floatTy(l.size), l.size, false, l.off));
      return true;
    }
    // _Complex in %f0 and on (GCC)
    case CC_SPARC32: {
      u32 s;
      if (!a.complex || !homogeneous(a, 2, s))
        return false;
      floatPieces(s == 16 ? 4 : 2, s == 16 ? 8 : s, p);
      return true;
    }
    // _Complex as the words of its memory from r3 on (GCC)
    case CC_PPC32:
      if (!a.complex)
        return false;
      imageWords(a, p, 4);
      return true;
    // _Complex in $f0 and $f1, MIPS $f0 and $f2; of integers its memory's
    // words in $0, MIPS $2 to $5 (not of char and short: GCC and clang differ)
    case CC_O32:
    case CC_ALPHA: {
      if (!a.complex || a.leaves[0].size > 8)
        return false;
      if (a.leaves[0].kind == AK_FLOAT)
        floatPieces(2, a.leaves[0].size, p);
      else if (M.cc == CC_O32 ? a.size < 8 : a.size > 8)
        return false;
      else
        imageWords(a, p, M.wordBits / 8);
      return true;
    }
    // %o0-%o3 and %f0-%f7
    case CC_SPARC64:
      if (a.size > 32)
        return false;
      sparc64Agg(a, p, 0, 4, false);
      return true;
    case CC_M68K:
      // gcc's modes: a record of one float in its float mode, else an
      // integer mode of the size or memory (BLKmode)
      if (a.modeless || a.zeros == 2)
        return false;
      if (!a.unions && a.leaves.n == 1 && a.leaves[0].kind == AK_FLOAT && a.leaves[0].size == a.size) {
        floatPieces(1, a.size, p);
        return true;
      }
      if (a.size != 1 && a.size != 2 && a.size != 4 && a.size != 8)
        return false;
      imageWords(a, p, 4);
      return true;
    // up to 16 bytes left-justified in r28 and r29
    case CC_PA64:
      if (!a.size || a.size > 16)
        return false;
      imageWords(a, p);
      return true;
    // right-justified in r28 or r28 (high) and r29
    case CC_PA32: {
      if (!a.size || a.size > 8)
        return false;
      u32 n = a.size > 4 ? 8 : 4;
      AbiPiece x = piece(n == 8 ? (u8)IT_I64 : (u8)IT_W, (u8)n, false, 0);
      x.shift = (u8)(8 * (n - a.size));
      p.pieces.push(x);
      return true;
    }
    // gcc's modes: one float's, or an integer mode of the size that the
    // alignment allows (STRICT_ALIGNMENT), in r0/r1; BLKmode in memory
    case CC_SH4: {
      u32 s;
      if (u32 n = sh4Floats(a, s)) {
        floatPieces(n, s, p);
        return true;
      }
      if (a.modeless || a.zeros == 2)
        return false;
      if (a.size != 1 && !(a.size == 2 && a.align >= 2) && !((a.size == 4 || a.size == 8) && a.align >= 4))
        return false;
      imageWords(a, p, 4, true);
      return true;
    }
    case CC_AVR:
      if (a.size > 8)
        return false;
      avrImage(a.size, p);
      return true;
    case CC_BFIN:
      if (!a.size || a.size > 8)
        return false;
      imageWords(a, p, 4, true);
      return true;
    case CC_AVR32: return avr32Mode(a, p);
    case CC_BPF:
      if (!a.size || a.size > 8)
        return false;
      p.pieces.push(piece(IT_W, (u8)a.size, false, 0));
      return true;
    default:
      return false;
    }
  }
  // several results (rivr's own): each in the next result register, the
  // integers after the C ones in the further argument registers (x86-64
  // rax, rdx, rdi, rsi, rcx, r8, r9; AArch64 x0-x7, RISC-V a0-a7, PowerPC
  // r3-r10, IA-64 r8-r11, Alpha $0 and a0-a5, m68k d0, d1, SH-4 r0, r1,
  // i860 r16-r27), floats in the float argument registers (IA-64 f8-f15,
  // Alpha $f0, $f1, $f16-$f21, m68k fp0, fp1, SH-4 dr0, dr2, i860 f8, f10,
  // f12, f14); more, or 64-bit integers of 32-bit targets, through memory
  bool riscv32() const { return M.cc == CC_ILP32D || M.cc == CC_ILP32F || M.cc == CC_ILP32; }
  RIVR_NOINLINE bool retMulti(const AbiArg& a, AbiPart& p) {
    u32 ni = 0, nf = 0;
    bool vfpOk = true, fits = true;
    for (const AbiLeaf& l : a.leaves) {
      if (l.kind == AK_FLOAT) {
        fits &= !M.softFloat && (!riscv32() || l.size <= flen());
        nf++;
        p.pieces.push(piece(floatTy(l.size), l.size, false, l.off));
        // AAPCS32: the floats back-filled into s0-s15
        if (M.cc == CC_AAPCS32 && vfpAlloc(1, l.size) < 0)
          vfpOk = false;
        continue;
      }
      fits &= l.size <= M.wordBits / 8;
      ni++;
      p.pieces.push(piece(IT_W, l.size, l.kind == AK_INT, l.off));
    }
    vfp = 0;
    return fits && ni <= ccDesc[M.cc].maxi && nf <= ccDesc[M.cc].maxf && vfpOk;
  }
  void run(const Vec<AbiArg>& params, const AbiArg& ret) {
    // the result's registers, or a hidden pointer to its memory first
    if (ret.ty == IT_VOID && ret.size) {
      if (ret.nonTrivial || !(ret.multi ? retMulti(ret, sig.ret) : retAggregate(ret, sig.ret))) {
        sig.ret.pieces.clear();
        sig.sret = true;
        sig.retPtr = M.cc == CC_SYSV_X64 || M.cc == CC_MS_X64 || M.cc == CC_O32 || M.cc == CC_N64 || M.cc == CC_I860 || M.cc == CC_I386 || M.cc == CC_ALPHA;
        if (M.cc == CC_I386)
          sig.pop = 4;
        sig.locFirst.push(sig.locs.n);
        // AAPCS64 and IA-64 pass it in x8 and r8, outside the argument registers
        if (M.cc == CC_AAPCS64 || M.cc == CC_IA64)
          loc(sig.locs, false, false, 8, 0);
        // SPARC V8: the word at 64(%sp), its reg the result size (the caller's unimp)
        else if (M.cc == CC_SPARC32)
          loc(sig.locs, true, false, ret.size & 0xfff, 64);
        else if (M.cc == CC_M68K)
          loc(sig.locs, false, false, 0, 0);  // a1
        // PA-RISC 32-bit: in r28 (register index 4 after the argument words)
        else if (M.cc == CC_PA32)
          loc(sig.locs, false, false, 4, 0);
        else if (M.cc == CC_SH4)
          loc(sig.locs, false, false, 2, 0);  // r2
        else if (M.cc == CC_PA64)
          loc(sig.locs, false, false, 8, 0);
        else if (M.cc == CC_BFIN)
          loc(sig.locs, false, false, 3, 0);  // P0
        else {
          AbiPart tmp;
          scalar(IT_W, tmp);
        }
      }
    } else if (ret.ty != IT_VOID) {
      sig.ret.pieces.push(piece(asInt(ret.ty), ret.ty == IT_F16 ? 2 : ret.ty == IT_F32 ? 4
                                                                  : ret.ty == IT_F128  ? 16
                                                                                       : 8,
                                false, 0));
    }
    for (const AbiArg& a : params) {
      AbiPart& p = sig.params.add();
      u32 at = sig.locs.n;
      param(a, p);
      // a location per word of each piece
      u32 k = at;
      for (AbiPiece& x : p.pieces) {
        sig.locFirst.push(k);
        k += pieceWords(x.ty);
      }
    }
    // (the argument words are counted in dw where there is an area for each)
    const CCDesc& cc = ccDesc[M.cc];
    const bool slots = cc.sk == SK_ELFV2 || cc.sk == SK_DW_ABOVE || cc.sk == SK_DW_HOME;
    sig.ngr = (u8)std::min(slots ? dw : g, 255u);
    sig.nfr = M.cc == CC_ALPHA ? sig.ngr : (u8)fr;
    // With no SSE there is no XMM save area to populate or read from va_list.
    if (M.cc == CC_SYSV_X64 && M.softFloat)
      sig.nfr = vaX64.regs[1].n;
    const VaDesc* va = vaDesc(M.cc, false);
    const bool array = va && !va->slot && (cc.sk != SK_ST || g < va->regs[0].n);
    sig.vaOff = array ? va->regs[0].off + va->regs[0].step * ((i32)(slots ? dw : g) - (va->regs[0].step < 0)) : (i32)st + (M.cc == CC_PPC32 ? 8 : 0);
    // ELFv2 2.2.3: the callee of '...' has the parameter save area
    u32 raw = cc.sk == SK_ELFV2      ? (variadic ? 8 * std::max(dw, 8u) : anyStack ? 8 * dw
                                                                                   : 0)
              : cc.sk == SK_DW_ABOVE ? (dw > cc.nreg ? cc.word * (dw - cc.nreg) : 0)
              : cc.sk == SK_G_ABOVE  ? (g > cc.nreg ? cc.word * (g - cc.nreg) : 0)
              : cc.sk == SK_DW_HOME  ? cc.word * (dw > cc.nreg ? dw : cc.nreg)
              : cc.sk == SK_G_HOME   ? cc.word * (g > cc.nreg ? g : cc.nreg)
                                     : st;
    sig.argStack = cc.align > 1 ? (u32)alignUp(raw, cc.align) : raw;
    // i386 Windows: stdcall, the callee pops its arguments (as MSVC's /Gz)
    if (M.cc == CC_I386 && M.pe)
      sig.pop = sig.argStack, sig.named = sig.argStack - (sig.sret ? 4 : 0) + elsewhere;
    // result words: integers and floats in their result registers; a pair's
    // low word first, in the higher register on big endian; SPARC numbers
    // singles (doubles in even pairs), V9 aggregates by offset; SH-4 too
    // (registers are numbered, not counted, see sh4Words)
    u32 ri = 0, rf = 0;
    vfp = 0;
    bool sparc = M.cc == CC_SPARC32 || M.cc == CC_SPARC64, at = M.cc == CC_SPARC64 && !ret.multi;
    if (sig.rets.n)
      return;
    if (sig.retPtr)
      loc(sig.rets, false, false, ri++, 0);
    // AVR: rivr's several results in r24, r22, r20, r18, the others' words
    // in 2, 4, 6 or 8 bytes ending at r25
    if (M.cc == CC_AVR) {
      u32 n = 0;
      for (AbiPiece& x : sig.ret.pieces)
        n += pieceWords(x.ty);
      u32 b = 2 * n;
      for (u32 k = 0; k < n; k++)
        loc(sig.rets, false, false, ret.multi ? 12 - k : (26 - b) / 2 + k, 0);
      return;
    }
    if (M.cc == CC_AVR32) {
      full = false;
      for (AbiPiece& x : sig.ret.pieces)
        avr32(sig.rets, x.ty == IT_F64 ? (u8)IT_I64 : x.ty);
      return;
    }
    for (AbiPiece& x : sig.ret.pieces) {
      bool soft = M.softFloat || (riscv32() && x.size > flen());
      if ((x.ty == IT_I64 || (soft && x.ty == IT_F64)) && M.wordBits == 32) {
        loc(sig.rets, false, false, M.bigEndian ? ri + 1 : ri, 0);
        loc(sig.rets, false, false, M.bigEndian ? ri : ri + 1, 0);
        ri += 2;
        continue;
      }
      bool fp = (isFloatTy(x.ty) || isVecTy(x.ty)) && !soft;
      if (fp && M.cc == CC_AAPCS32) {
        vfpLoc(sig.rets, (u32)vfpAlloc(1, x.size), x.size);
        continue;
      }
      u32 r = fp ? rf++ : ri++;
      if (at)
        r = fp ? x.off / 4 : x.off / 8;
      else if ((sparc || M.cc == CC_SH4) && fp && (ret.multi || x.size != 4))
        r *= 2;
      loc(sig.rets, false, fp, r, 0);
      sig.rets.back().ptr = ret.ptr;
      sig.rets.back().vec = isVecTy(x.ty) ? x.size : 0;
      sig.rets.back().high = M.cc == CC_N64 && !ret.extended && ret.leaves.n == 1 && fp && r;
    }
  }
};

}  // namespace

const VaDesc* vaDesc(u8 cc, bool macho) {
  switch (cc) {
  case CC_SYSV_X64: return &vaX64;
  case CC_AAPCS64: return macho ? &vaDarwin : &vaArm64;
  case CC_PPC32: return &vaPpc32;
  case CC_I386: return &vaStack32;
  case CC_M68K:
  case CC_AVR32: return &vaM68k;
  case CC_SH4: return &vaSh4;
  case CC_IA64: return &vaIa64;
  case CC_PA32: return &vaPa32;
  case CC_PA64: return &vaPa64;
  case CC_BFIN: return &vaBfin;
  case CC_I860: return &vaI860;
  case CC_AVR: return &vaAvr;
  case CC_MS_X64: return &vaWin64;
  case CC_ELFV2: return &vaElfV2;
  case CC_LP64D: return &vaRv64;
  case CC_AAPCS32: return &vaArm32;
  case CC_ALPHA: return &vaAlpha;
  case CC_O32: return &vaO32;
  case CC_N64: return &vaN64;
  case CC_SPARC32: return &vaSparc;
  case CC_SPARC64: return &vaSparc64;
  case CC_ILP32D:
  case CC_ILP32F:
  case CC_ILP32: return &vaRv32;
  default: return nullptr;
  }
}

void abiSignature(const IRModule& M, const Vec<AbiArg>& params, const AbiArg& ret, AbiSig& sig, bool variadic, u8 cc) {
  u8 effCC = cc ? cc : M.cc;
  if (effCC == CC_JIT) {
    u32 maxG = M.cc == CC_AAPCS64 ? 10u : 8u;
    u32 maxF = 8u;
    u32 g = 0, fr = 0, st = 0;
    for (const AbiArg& arg : params) {
      AbiPart& p = sig.params.add();
      u32 at = sig.locs.n;
      u8 ty = arg.ty == IT_VOID ? (u8)IT_W : arg.ty;
      u32 sz = arg.size ? arg.size : (isFloatTy(ty) ? floatBits(ty) / 8 : M.wordBits / 8);
      p.pieces.push(AbiPiece{ty, (u8)sz, false, 0, 0});
      sig.locFirst.push(at);
      bool fp = (isFloatTy(ty) || isVecTy(ty)) && !M.softFloat;
      ArgLoc l;
      l.fp = fp;
      l.vec = isVecTy(ty) ? (u8)sz : 0;
      if (fp) {
        if (fr < maxF) {
          l.reg = (u16)fr++;
        } else {
          if (l.vec)
            st = (u32)alignUp(st, 16);
          l.stack = true;
          l.off = (i32)st;
          st += l.vec ? l.vec : 8u;
        }
      } else if (g < maxG) {
        l.reg = (u16)g++;
      } else {
        l.stack = true;
        l.off = (i32)st;
        st += 8;
      }
      sig.locs.push(l);
    }
    sig.ngr = (u8)g;
    sig.nfr = (u8)fr;
    sig.argStack = st;
    if (ret.ty != IT_VOID) {
      u32 sz = ret.size ? ret.size : (isFloatTy(ret.ty) ? floatBits(ret.ty) / 8 : M.wordBits / 8);
      sig.ret.pieces.push(AbiPiece{ret.ty, (u8)sz, false, 0, 0});
      ArgLoc r;
      r.fp = (isFloatTy(ret.ty) || isVecTy(ret.ty)) && !M.softFloat;
      r.vec = isVecTy(ret.ty) ? (u8)sz : 0;
      r.reg = 0;
      sig.rets.push(r);
    }
    return;
  }
  Abi a(M, sig);
  a.variadic = variadic;
  a.full = variadic && M.cc == CC_AVR;
  a.run(params, ret);
}

void i386Regparm(IRModule& M) {
  Vec<u8> esc;
  esc.resize(M.funcs.n);
  for (const Global& g : M.globals)
    for (const GlobalRef& r : g.refs)
      if (r.func && r.index < M.funcs.n)
        esc[r.index] = 1;
  for (IRFunc* fn : M.funcs)
    for (Block* b : fn->blocks)
      for (Inst* i : b->insts)
        if (!i->dead && i->op == Op::Func && (u32)i->imm < M.funcs.n)
          esc[(u32)i->imm] = 1;
  for (IRFunc* f : M.funcs) {
    bool vec = false;
    for (const ArgLoc& l : f->abi.locs)
      vec |= l.vec != 0;
    if (vec || f->exported || !f->blocks.n || (M.hasMain && f->index == M.mainIdx) ||
        f->cConv || esc[f->index] ||
        f->sret || f->variadic || (f->abi.pop && !M.pe) || !f->abi.locs.n)
      continue;
    i386Regs(f->abi, 3, false);
    f->abi.pop = 0;
  }
}
