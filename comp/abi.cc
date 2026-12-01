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
// at the end), 64-bit PowerPC ELFv2 (the parameter save area, doubleword k
// in r3+k, homogeneous float aggregates in f1-f13) and 32-bit PowerPC
// System V (aggregates by reference and returned through memory), IA-64
// software conventions (eight argument slots in out0-7, floats and
// homogeneous float aggregates in f8-f15 taking their slots, the rest at
// 16(sp); results in r8-r11 or f8-f15, larger ones through memory at r8),
// the PA-RISC 32-bit runtime (four argument words in r26-r23, floats in
// fr4-fr7, aggregates up to 8 bytes right-justified, larger by reference,
// results in r28/r29 or fr4, a result address in r28). Union
// fields overlap; RISC-V never passes unions in float registers.
#include "abi.h"

namespace {

struct Abi {
  const IRModule& M;
  AbiSig& sig;
  u32 g = 0, fr = 0, st = 0;  // next integer and float register, stack bytes
  u32 dw = 0;                 // ELFv2 parameter save area doubleword
  bool anyStack = false;

  Abi(const IRModule& m, AbiSig& s) : M(m), sig(s) {}

  u32 ngpr() const { return M.cc == CC_SYSV_X64 ? 6 : 8; }
  u32 nfpr() const { return M.cc == CC_ELFV2 ? 13 : 8; }
  static u32 words(u32 size) { return (size + 7) / 8; }

  void loc(Vec<ArgLoc>& out, bool stack, bool fp, u32 reg, i32 off) {
    ArgLoc l;
    l.stack = stack;
    l.fp = fp;
    l.reg = (u16)reg;
    l.off = off;
    out.push(l);
    anyStack |= stack;
  }
  void stackSlot(u32 bytes, bool fp) {
    loc(sig.locs, true, fp, 0, (i32)st);
    st += bytes;
  }
  static AbiPiece piece(u8 ty, u8 size, bool sign, u32 off) { return AbiPiece{ty, size, sign, 0, off}; }

  // --- aggregates ---

  // n members of s bytes: all leaves floats of one size, covering the
  // aggregate without padding, at most max members (union members overlap,
  // the largest counts, as in clang's isHomogeneousAggregate)
  static u32 homogeneous(const AbiArg& a, u32 max, u32& s) {
    if (!a.leaves.n || a.leaves[0].kind != AK_FLOAT) return 0;
    s = a.leaves[0].size;
    u32 n = a.size / s;
    if (n > max || n * s != a.size) return 0;
    u64 covered = 0;
    for (const AbiLeaf& l : a.leaves) {
      if (l.kind != AK_FLOAT || l.size != s || l.off % s) return 0;
      covered |= 1ull << (l.off / s);
    }
    return covered == (1ull << n) - 1 ? n : 0;
  }
  void floatPieces(u32 n, u32 s, AbiPart& p) {
    for (u32 k = 0; k < n; k++) p.pieces.push(piece(floatTy(s), (u8)s, false, k * s));
  }
  static u8 floatTy(u32 size) { return size == 4 ? (u8)IT_F32 : (u8)IT_F64; }
  // the memory image as words, the last one partial
  void imageWords(const AbiArg& a, AbiPart& p) {
    u32 n = words(a.size);
    for (u32 k = 0; k < n; k++) {
      AbiPiece x = piece(IT_W, 8, false, 8 * k);
      // big-endian ELFv2 aggregates below a doubleword are right-justified
      if (M.cc == CC_ELFV2 && M.bigEndian && a.size < 8) x.shift = (u8)(8 * (8 - a.size));
      p.pieces.push(x);
    }
  }
  // x86-64 eightbyte classes: SSE when only floats are in it, a float when
  // nothing follows one at its start
  void x64Classes(const AbiArg& a, AbiPart& p, u32& ni, u32& nf) {
    ni = nf = 0;
    for (u32 e = 0; e < words(a.size); e++) {
      bool any = false, intg = false;
      u32 bytes = 0, first = ~0u;
      for (const AbiLeaf& l : a.leaves) {
        if (l.off < 8 * e || l.off >= 8 * e + 8) continue;
        any = true;
        intg |= l.kind != AK_FLOAT;
        if (l.off + l.size - 8 * e > bytes) bytes = l.off + l.size - 8 * e;
        if (l.off < first) first = l.off;
      }
      if (!any || intg) { p.pieces.push(piece(IT_W, 8, false, 8 * e)); ni++; continue; }
      p.pieces.push(piece(bytes <= 4 && first == 8 * e ? (u8)IT_F32 : (u8)IT_F64, bytes <= 4 && first == 8 * e ? 4 : 8, false, 8 * e));
      nf++;
    }
  }
  // RISC-V: one float field, two floats, or a float and an integer; never
  // with a union
  bool lp64dFlat(const AbiArg& a, AbiPart& p, u32 gfree, u32 ffree) {
    u32 n = a.leaves.n, nf = 0;
    if (!n || n > 2 || a.unions) return false;
    for (const AbiLeaf& l : a.leaves) {
      if (l.kind == AK_FLOAT) nf++;
      if (l.size > 8) return false;
    }
    if (!nf || nf > ffree || n - nf > gfree) return false;
    for (const AbiLeaf& l : a.leaves) {
      if (l.kind == AK_FLOAT) p.pieces.push(piece(floatTy(l.size), l.size, false, l.off));
      else p.pieces.push(piece(IT_W, l.size, l.kind == AK_INT, l.off));
    }
    return true;
  }

  // --- parameters ---

  void param(const AbiArg& a, AbiPart& p) {
    if (a.ty != IT_VOID) { scalar(a.ty, p); return; }
    switch (M.cc) {
    case CC_SYSV_X64: {
      u32 ni = 0, nf = 0;
      if (a.size <= 16) x64Classes(a, p, ni, nf);
      if (a.size > 16 || g + ni > 6 || fr + nf > 8) {
        p.pieces.clear();
        imageWords(a, p);
        for (u32 k = 0; k < p.pieces.n; k++) stackSlot(8, false);
        return;
      }
      for (AbiPiece& x : p.pieces) place(isFloatTy(x.ty));
      return;
    }
    case CC_AAPCS64: {
      u32 s;
      if (u32 n = homogeneous(a, 4, s)) {
        if (fr + n <= 8) {
          floatPieces(n, s, p);
          for (u32 k = 0; k < n; k++) place(true);
          return;
        }
        fr = 8;
        imageWords(a, p);
        for (u32 k = 0; k < p.pieces.n; k++) stackSlot(8, false);
        return;
      }
      if (a.size > 16) { indirect(p); return; }
      imageWords(a, p);
      if (g + p.pieces.n <= 8) { for (u32 k = 0; k < p.pieces.n; k++) place(false); return; }
      g = 8;
      for (u32 k = 0; k < p.pieces.n; k++) stackSlot(8, false);
      return;
    }
    case CC_LP64D:
      if (lp64dFlat(a, p, 8 - (g < 8 ? g : 8), 8 - (fr < 8 ? fr : 8))) {
        for (AbiPiece& x : p.pieces) place(isFloatTy(x.ty));
        return;
      }
      if (a.size > 16) { indirect(p); return; }
      imageWords(a, p);
      for (u32 k = 0; k < p.pieces.n; k++) place(false);
      return;
    case CC_ELFV2: {
      u32 s, n = homogeneous(a, 8, s), dw0 = dw;
      if (n) {
        // members beyond f13 go to their place in the save area
        floatPieces(n, s, p);
        for (u32 k = 0; k < n; k++) {
          if (fr < 13) loc(sig.locs, false, true, fr++, 0);
          else {
            loc(sig.locs, true, true, 0, (i32)(32 + 8 * dw0 + k * s));
            sig.locs.back().single = s == 4;
          }
        }
        dw += words(a.size);
        return;
      }
      imageWords(a, p);
      for (u32 k = 0; k < p.pieces.n; k++) {
        if (dw < 8) loc(sig.locs, false, false, dw, 0);
        else loc(sig.locs, true, false, 0, (i32)(32 + 8 * dw));
        dw++;
      }
      return;
    }
    case CC_IA64: {
      u32 s, n = homogeneous(a, 8, s), w = words(a.size);
      if (n && fr + n <= 8 && dw + w <= 8) {
        floatPieces(n, s, p);
        for (u32 k = 0; k < n; k++) loc(sig.locs, false, true, fr++, 0);
        dw += w;
        return;
      }
      imageWords(a, p);
      for (u32 k = 0; k < p.pieces.n; k++) ia64Slot(false);
      return;
    }
    // PA-RISC 32-bit: up to 8 bytes right-justified in a word or an
    // aligned word pair, larger ones by reference
    case CC_PA32: {
      if (!a.size || a.size > 8) { indirect(p); return; }
      u32 n = a.size > 4 ? 8 : 4;
      AbiPiece x = piece(n == 8 ? (u8)IT_I64 : (u8)IT_W, (u8)n, false, 0);
      x.shift = (u8)(8 * (n - a.size));
      p.pieces.push(x);
      pa32(x.ty);
      return;
    }
    default:  // CC_PPC32
      indirect(p);
      return;
    }
  }
  // the next argument slot: out0-7 (floats in the next of f8-f15), then
  // the stack words after the 16-byte scratch area
  void ia64Slot(bool fp) {
    if (dw < 8) loc(sig.locs, false, fp, fp ? fr++ : dw, 0);
    else loc(sig.locs, true, fp, 0, (i32)(8 * (dw - 8)));
    dw++;
  }
  // a pointer to a copy
  void indirect(AbiPart& p) {
    p.indirect = true;
    scalar(IT_W, p);
  }
  // the next register of a class, else a stack word
  void place(bool fp) {
    if (fp ? fr < nfpr() : g < ngpr()) { loc(sig.locs, false, fp, fp ? fr++ : g++, 0); return; }
    stackSlot(8, fp);
  }
  void scalar(u8 ty, AbiPart& p) {
    bool fp = isFloatTy(ty);
    AbiPiece x = piece(ty, ty == IT_F32 ? 4 : 8, false, 0);
    switch (M.cc) {
    case CC_LP64D:
      // floats past the float registers take integer registers
      if (fp && fr >= 8 && g < 8) { x.ty = IT_W; p.pieces.push(x); place(false); return; }
      p.pieces.push(x);
      place(fp);
      return;
    case CC_ELFV2:
      p.pieces.push(x);
      if (fp ? fr < 13 : dw < 8) loc(sig.locs, false, fp, fp ? fr++ : dw, 0);
      else loc(sig.locs, true, fp, 0, (i32)(32 + 8 * dw));
      dw++;
      return;
    case CC_PPC32:
      p.pieces.push(x);
      ppc32(ty);
      return;
    case CC_IA64:
      p.pieces.push(x);
      ia64Slot(fp);
      return;
    case CC_PA32:
      p.pieces.push(x);
      pa32(ty);
      return;
    default:
      p.pieces.push(x);
      place(fp);
    }
  }
  // words in r3-r10, 64-bit pairs in an aligned register pair with the
  // high word first, floats in f1-f8; the rest at 8(r1), pairs and doubles
  // 8-byte aligned; a pair gives two locations, low word first
  void ppc32(u8 t) {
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
      if (fr < 8) loc(sig.locs, false, true, fr++, 0);
      else { st = (u32)alignUp(st, sz); loc(sig.locs, true, true, 0, (i32)(8 + st)); st += sz; }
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
  void pa32(u8 t) {
    bool fp = isFloatTy(t);
    if (t == IT_I64 || t == IT_F64) {
      g += g & 1;
      if (g + 1 < 4 && fp) loc(sig.locs, false, true, g + 1, 0);
      else if (g + 1 < 4) { loc(sig.locs, false, false, g, 0); loc(sig.locs, false, false, g + 1, 0); }
      else if (fp) loc(sig.locs, true, true, 0, -40 - 4 * (i32)g);
      else { loc(sig.locs, true, false, 0, -36 - 4 * (i32)g); loc(sig.locs, true, false, 0, -40 - 4 * (i32)g); }
      g += 2;
    } else {
      if (g < 4) loc(sig.locs, false, fp, g, 0);
      else loc(sig.locs, true, fp, 0, -36 - 4 * (i32)g);
      g++;
    }
  }

  // --- results ---

  // registers of a returned aggregate, false for memory (sret)
  bool retAggregate(const AbiArg& a, AbiPart& p) {
    switch (M.cc) {
    case CC_SYSV_X64: {
      if (a.size > 16) return false;
      u32 ni, nf;
      x64Classes(a, p, ni, nf);
      return true;
    }
    case CC_AAPCS64: {
      u32 s;
      if (u32 n = homogeneous(a, 4, s)) { floatPieces(n, s, p); return true; }
      if (a.size > 16) return false;
      imageWords(a, p);
      return true;
    }
    case CC_LP64D:
      if (lp64dFlat(a, p, 2, 2)) return true;
      if (a.size > 16) return false;
      imageWords(a, p);
      return true;
    case CC_ELFV2: {
      u32 s;
      if (u32 n = homogeneous(a, 8, s)) { floatPieces(n, s, p); return true; }
      if (a.size > 16) return false;
      imageWords(a, p);
      return true;
    }
    case CC_IA64: {
      u32 s;
      if (u32 n = homogeneous(a, 8, s)) { floatPieces(n, s, p); return true; }
      if (a.size > 32) return false;
      imageWords(a, p);
      return true;
    }
    // right-justified in r28 or r28 (high) and r29
    case CC_PA32: {
      if (!a.size || a.size > 8) return false;
      u32 n = a.size > 4 ? 8 : 4;
      AbiPiece x = piece(n == 8 ? (u8)IT_I64 : (u8)IT_W, (u8)n, false, 0);
      x.shift = (u8)(8 * (n - a.size));
      p.pieces.push(x);
      return true;
    }
    default:
      return false;
    }
  }
  // several results (rivr's own): each in the next result register, the
  // integers after the C ones in the further argument registers (x86-64
  // rax, rdx, rdi, rsi, rcx, r8, r9; AArch64 x0-x7, RISC-V a0-a7, PowerPC
  // r3-r10, IA-64 r8-r11), floats in the float argument registers (IA-64
  // f8-f15); more, or 64-bit integers of 32-bit targets, through memory
  bool retMulti(const AbiArg& a, AbiPart& p) {
    u32 ni = 0, nf = 0, maxi = M.cc == CC_SYSV_X64 ? 7 : M.cc == CC_IA64 ? 4 : 8;
    for (const AbiLeaf& l : a.leaves) {
      if (l.kind == AK_FLOAT) { nf++; p.pieces.push(piece(floatTy(l.size), l.size, false, l.off)); continue; }
      if (l.size > M.wordBits / 8) return false;
      ni++;
      p.pieces.push(piece(IT_W, l.size, l.kind == AK_INT, l.off));
    }
    return ni <= maxi && nf <= 8;
  }
  void run(const Vec<AbiArg>& params, const AbiArg& ret) {
    // the result's registers, or a hidden pointer to its memory first
    if (ret.ty == IT_VOID && ret.size) {
      if (!(ret.multi ? retMulti(ret, sig.ret) : retAggregate(ret, sig.ret))) {
        sig.ret.pieces.clear();
        sig.sret = true;
        sig.retPtr = M.cc == CC_SYSV_X64;
        sig.locFirst.push(sig.locs.n);
        // AAPCS64 and IA-64 pass it in x8 and r8, outside the argument registers
        if (M.cc == CC_AAPCS64 || M.cc == CC_IA64) loc(sig.locs, false, false, 8, 0);
        // PA-RISC 32-bit: in r28 (register index 4 after the argument words)
        else if (M.cc == CC_PA32) loc(sig.locs, false, false, 4, 0);
        else { AbiPart tmp; scalar(IT_W, tmp); }
      }
    } else if (ret.ty != IT_VOID) {
      sig.ret.pieces.push(piece(ret.ty, ret.ty == IT_F32 ? 4 : 8, false, 0));
    }
    for (const AbiArg& a : params) {
      AbiPart& p = sig.params.add();
      u32 at = sig.locs.n;
      param(a, p);
      // a location per piece, two for a 64-bit piece of a 32-bit target
      u32 k = at;
      for (AbiPiece& x : p.pieces) {
        sig.locFirst.push(k);
        k += x.ty == IT_I64 && M.wordBits == 32 ? 2 : 1;
      }
    }
    if (M.cc == CC_ELFV2) sig.argStack = anyStack ? 8 * dw : 0;
    else if (M.cc == CC_PPC32) sig.argStack = (u32)alignUp(st, 8);
    else if (M.cc == CC_IA64) sig.argStack = dw > 8 ? 8 * (dw - 8) : 0;
    else if (M.cc == CC_PA32) sig.argStack = g > 4 ? (u32)alignUp(4 * (g - 4), 8) : 0;
    else sig.argStack = st;
    // result words: integers and floats in their result registers
    u32 ri = 0, rf = 0;
    if (sig.retPtr) loc(sig.rets, false, false, ri++, 0);
    for (AbiPiece& x : sig.ret.pieces) {
      if (x.ty == IT_I64 && M.wordBits == 32) {
        loc(sig.rets, false, false, ri + 1, 0);
        loc(sig.rets, false, false, ri, 0);
        ri += 2;
        continue;
      }
      bool fp = isFloatTy(x.ty);
      loc(sig.rets, false, fp, fp ? rf++ : ri++, 0);
    }
  }
};

} // namespace

void abiSignature(const IRModule& M, const Vec<AbiArg>& params, const AbiArg& ret, AbiSig& sig) {
  Abi a(M, sig);
  a.run(params, ret);
}
