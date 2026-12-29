// rivr - C calling conventions of the targets
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "ir.h"

// A parameter or result: a scalar of IR type ty (and C size bytes), or an aggregate (ty
// IT_VOID) of size bytes with its scalar fields (leaves) in order; those of
// unions overlap.
enum AbiKind : u8 { AK_INT,
                    AK_UINT,
                    AK_PTR,
                    AK_FLOAT,
                    AK_VEC,       // a vector
                    AK_MEMORY };  // one no register holds
// field: one of the aggregate's own fields, not in an inner struct or array (a vector: the whole type);
// in: within an array (1) or a union (2), integers to SPARC V9, a _Complex (4); begins: the
// fields starting here, not 1 for the bytes of bit-fields
struct AbiLeaf {
  u32 off;
  u8 size;
  u8 kind;
  bool field = true;
  u8 in = 0;
  u32 begins = 1;
};
struct AbiArg {
  static constexpr bool relocatable = true;
  static constexpr bool zeroInit = true;
  u8 ty = IT_VOID;
  u32 size = 0;
  u32 align = 0;            // of the aggregate
  u32 natAlign = 0;         // of its members, without an attribute of its own (AAPCS)
  bool unions = false;      // holds a union
  bool vectors = false;     // holds a vector of 16 bytes and more
  bool raised = false;      // i386: an attribute aligned it or a member above a word
  bool modeless = false;    // m68k, SH-4: a member of a size that GCC has no mode for
  u8 zeros = 0;             // 1: holds an array [0], 2: ends in a flexible one
  bool empties = false;     // a member of its own without a scalar
  bool multi = false;       // several results: each in its own register, like arguments
  bool complex = false;     // C's _Complex
  bool extended = false;    // no aggregate, but a long double in halves
  bool dots = false;        // an argument of '...' that VaDesc::words passes in the integer slots, AVR32 on the stack
  bool nonTrivial = false;  // C++ non-trivial return: always via sret
  bool ptr = false;         // a pointer scalar
  bool count = false;       // the vector registers used by a call of '...' (x86-64: in al)
  Vec<AbiLeaf> leaves;
};

// How it passes: as IR values (pieces) of type ty, loaded from offset off
// of an aggregate with size bytes (sign extended), shifted right by shift
// bits (big-endian aggregates right-justified in a register); or by
// reference, one pointer piece to a copy.
struct AbiPiece {
  u8 ty;
  u8 size;
  bool sign;
  u8 shift;
  u32 off;
};
struct AbiPart {
  static constexpr bool relocatable = true;
  static constexpr bool zeroInit = true;
  bool indirect = false;
  Vec<AbiPiece> pieces;
};

// The signature as IR values: the hidden result pointer (sret) first,
// then the parameters' pieces; a result through sret is the pointer
// (retPtr, x86-64) or nothing. Locations are per word after
// legalization (a 64-bit piece on a 32-bit target has two, low first),
// locFirst the first of each piece; argStack the stack argument bytes.
struct AbiSig {
  static constexpr bool relocatable = true;
  static constexpr bool zeroInit = true;
  bool sret = false, retPtr = false;
  Vec<AbiPart> params;
  AbiPart ret;
  Vec<ArgLoc> locs, rets;
  Vec<u32> locFirst;
  u32 argStack = 0, pop = 0, named = 0;
  u32 stackAlign = 0;   // the largest of an aggregate there (x86-64)
  u8 ngr = 0, nfr = 0;  // integer and float argument registers used up
  i32 vaOff = 0;        // of the first argument of '...' from the stack arguments
  Vec<u8> argBits;      // CallSig's
  u8 retBits = 0;
};

void abiSignature(const IRModule& M, const Vec<AbiArg>& params, const AbiArg& ret, AbiSig& sig, bool variadic = false, u8 cc = 0);

// How a function defined with '...' reads its arguments. regs: where va_start
// saves argument register k of the integers and the floats that no named
// parameter took, at off + k * step in an area of the frame of slot bytes; slot 0:
// in front of the stack arguments, in the caller's frame or, below them, the
// callee's, with which they are one array of words that a plain pointer walks.
struct VaRegs {
  u8 n;
  i8 step;  // negative: the arguments grow down
  i16 off;
  u8 ty;               // as which they are stored
  u8 first = 0;        // ArgLoc::reg of register 0
  bool pairs = false;  // SH-4: floats by pairs, whole ones
};
// a member of a va_list that is a structure: size bytes (0: a pointer),
// at va_start add + mul * the registers used, or an address + add (+ mul *
// the integer or float registers used)
enum VaFrom : u8 { VA_INTS,
                   VA_FLOATS,
                   VA_STACK,
                   VA_SAVED,
                   VA_SAVED_INTS,
                   VA_SAVED_FLOATS };
struct VaField {
  const char* name;
  u8 size;
  bool sign;
  VaFrom from;
  i16 mul, add;
};
struct VaDesc {
  VaRegs regs[2];
  u8 slot;
  u8 align;    // a pointer's arguments start at most this aligned
  bool words;  // floats of '...' (a pointer's only) and structures of them as integers
  bool chars;  // a pointer to char, not void
  const char* tag;
  VaField fields[5];
};
// null: the target defines no such functions
const VaDesc* vaDesc(u8 cc, bool macho);
// up to n words of integers in eax, edx, ecx; whole: a 64-bit one that does not fit ends them (GCC's regparm)
template <class Sig>
void i386Regs(Sig& sig, u32 n, bool whole) {
  for (const ArgLoc& l : sig.locs)
    if (!l.stack)
      return;
  Vec<u32> sz;
  for (u32 k = 0; k < sig.locs.n; k++)
    sz.push((k + 1 < sig.locs.n ? (u32)sig.locs[k + 1].off : sig.argStack) - (u32)sig.locs[k].off);
  u32 reg = 0, st = 0;
  for (u32 k = 0, p = 0; k < sig.locs.n; k++) {
    ArgLoc& l = sig.locs[k];
    if (whole && p < sig.locFirst.n && sig.locFirst[p] == k) {
      u32 end = ++p < sig.locFirst.n ? sig.locFirst[p] : sig.locs.n;
      if (!l.fp && reg + end - k > n)
        reg = n;
    }
    l.stack = l.fp || sz[k] != 4 || reg >= n;
    l.off = l.stack ? (i32)st : 0;
    if (l.stack)
      st += sz[k];
    else
      l.reg = reg++;
  }
  sig.argStack = st;
}
// internal non-escaping i386 functions: up to 3 integer words in eax, edx, ecx
void i386Regparm(IRModule& M);
