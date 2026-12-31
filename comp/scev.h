// rivr - affine induction-variable analysis and alias disambiguation helpers
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "ir.h"

// symbolic invariant term f * v in a linear IV expression
struct SymTerm {
  Inst* v;
  i64 f;
};

// affine expression: base + scale * iv + offset (with optional IV stride)
struct Affine {
  Inst* base = nullptr;
  Inst* iv = nullptr;
  i64 stride = 0;
  i64 scale = 0;
  i64 offset = 0;
  bool extra = false;
  bool neg = false;  // the base subtracted (decomposeUnitIndex)
};

// address decomposed into base + (idx << sh) + off
struct ScaledAddr {
  Inst* base = nullptr;
  Inst* idx = nullptr;
  u32 sh = 0;
  i64 off = 0;
  bool near(const ScaledAddr& a) const { return base == a.base && idx == a.idx && sh == a.sh; }  // only the offsets differ
};

// constant or fixed object address, valid anywhere in the function
inline bool fixedAddr(Inst* v) { return v->op == Op::Const || v->op == Op::Global || v->op == Op::Slot; }
inline bool isObject(Inst* x) { return x && (x->op == Op::Slot || x->op == Op::Global); }
inline bool sameObject(Inst* a, Inst* b) {
  return a == b || (isObject(a) && isObject(b) && a->op == b->op && a->imm == b->imm);
}
inline bool distinctObjects(Inst* a, Inst* b) { return a && b && (a->op != b->op || a->imm != b->imm); }
bool sameAddr(Inst* a, Inst* b);
inline bool sameBase(Inst* a, Inst* b) { return a == b || (a && b && sameAddr(a, b)); }

// whether accesses of sizes szA and szB at offset difference dk = offA - offB
// are provably disjoint modulo period > 0
inline bool modDisjoint(i64 dk, u64 period, u32 szA, u32 szB) {
  if (!szA || !szB || !period || period > (u64)INT64_MAX || period < (u64)szA + szB)
    return false;
  u64 rd;
  if ((period & (period - 1)) == 0) {
    rd = (u64)dk & (period - 1);
  } else {
    i64 r = dk % (i64)period;
    rd = (u64)(r < 0 ? r + (i64)period : r);
  }
  return rd >= szB && period - rd >= szA;
}

// whether [offA, offA + szA) and [offB, offB + szB) overlap (0: unknown size),
// modulo the address space where pointers are narrower than 64 bits
inline bool constOffsetsOverlap(const IRModule& M, i64 offA, u32 szA, i64 offB, u32 szB) {
  if (M.ptrBits < 64)
    return !modDisjoint((i64)((u64)offA - (u64)offB), 1ull << M.ptrBits, szA, szB);
  return !szA || !szB || ((__int128)offA < (__int128)offB + szB && (__int128)offB < (__int128)offA + szA);
}

// peel a constant Mul/Shl scale factor from e into inner * fac
bool constScale(const Inst* e, Inst*& inner, i64& fac, u32 maxSh, bool commMul, bool maskSh = false);
// decompose a into base + (idx << sh) + off
ScaledAddr decomposeScaledAddr(Inst* a, bool allowUnscaled = false);

// decompose e as base + scale * iv + offset (at most one invariant base, overflow-checked offset)
bool decomposeAffine(Inst* e, Inst* iv, const Vec<u8>& inLoop, Affine& out, u32 maxDepth = 8);
// decompose e as scale * iv + offset + sum(f * v) where step is iv + stepVal
bool decomposeLinear(Inst* e, Inst* iv, Inst* step, Affine& out, const Vec<u8>* inLoop = nullptr, Vec<SymTerm>* sym = nullptr,
                     u32 depth = 0);
// decompose e as an index term of iv with scale > 0 and canonicalized invariant terms sym
bool decomposeIVTerm(Inst* e, Inst* iv, Inst* step, const Vec<u8>& inLoop, Affine& out, Vec<SymTerm>& sym);
// decompose t as scale * iv + offset for strided vector addresses, optionally marking role[t->id] = 2
bool decomposeStridedIndex(Inst* t, Inst* iv, bool (*inLoop)(Inst*, void*), void* ctx, Affine& out, IdVec<u8>* role = nullptr,
                           u32 depth = 8);
// decompose t as (+/-iv) + offset + optional invariant base, marking role[t->id] = 2
bool decomposeUnitIndex(Inst* t, Inst* iv, i32 sign, bool (*isInv)(Inst*, void*), void* ctx, Affine& out, IdVec<u8>* role = nullptr,
                        u32 depth = 4);
// constant byte stride of a pointer phi or inv + scale * iv in loop header H (0 if none)
i64 loopStride(Inst* x, Block* H, const Vec<u8>& inLoop);

// --- induction variables and loop tests: the recurrences of a loop and what it counts
// (Bachmann, Wise, Zima, "Chains of Recurrences", ISSAC 1994) ---

// the add recurrence {init, +, step}: the word phi iv of a loop header takes on
// next, the sum add = iv + step or its extension ext, on the loop's back edges
struct AddRec {
  Inst *iv = nullptr, *next = nullptr, *add = nullptr, *ext = nullptr, *step = nullptr;
  bool konst() const { return step->op == Op::Const; }
};
// next as iv + step (iv first), with exts also an extension of the sum
bool addRec(Inst* iv, Inst* next, AddRec& r, bool exts = false);
// iv as a recurrence of the loop its block heads, entered by edge pk alone: the others pass one next
bool addRec(Inst* iv, u32 pk, AddRec& r, bool exts = false);

// the branch of T as a loop's test: the loop goes on while a rel b, in cmp's order
struct LoopTest {
  enum Rel : u8 { LT,
                  LE,
                  NE };
  Block *T = nullptr, *X = nullptr;
  Inst *cmp = nullptr, *a = nullptr, *b = nullptr;
  Rel rel = LT;
  bool cont = true;  // where cmp holds
  bool sign() const { return cmp->op == Op::LtS || cmp->op == Op::LeS; }
  Op lt() const { return sign() ? Op::LtS : Op::LtU; }
};
// with cont the branch's first target stays in the loop, else its second
bool loopTest(Block* T, bool cont, LoopTest& t);
// one target of the branch in the loop, the other outside
bool loopTest(Block* T, const Vec<u8>& in, LoopTest& t);
// the header H's own test, into its first target while its word phi t.a is below t.b
// (with off also t.a + *off < t.b, *off >= 0, maybe extended: *ext)
bool headerTest(Block* H, LoopTest& t, i64* off = nullptr, Inst** ext = nullptr);

// a test on a recurrence of the loop headed by H, lk its only back edge: it goes on while
// x rel n (down: n rel x), x (or what x extends) the phi r.iv, or post the sum r.add it takes on
struct Counted {
  LoopTest t;
  AddRec r;
  Inst *x = nullptr, *n = nullptr;
  bool down = false, post = false;
};
bool counted(const LoopTest& t, Block* H, u32 lk, Counted& c, bool exts = false);
// the iterations of a loop that goes on while x rel n (down: n rel x) in a signed or unsigned
// order of bits, for x from i0 by step, tested before each (post: after it); false where it
// does not end before x wraps (a step of one to x != n may: the count is modulo 2^bits)
bool constTrips(i64 i0, i64 step, i64 n, LoopTest::Rel rel, bool down, bool sign, u32 bits, bool post, u64& trips);

// alias disambiguation helpers
bool noSlotRef(Inst* x);
bool derivedFromArg(Inst* a, u32 depth = 0);
// false when bases a and b are provably disjoint objects (or b is read-only when bReadOnlyOk)
bool mayAliasBase(const IRModule& M, Inst* a, Inst* b, bool bReadOnlyOk = false);
// largest power-of-2 factor (up to 64) known to divide x
u64 pow2Align(Inst* x, u32 depth = 4);
// decompose p = root + align * K + modOff (mod align) for GCD non-aliasing in block B
void modAddrInfo(Inst* p, Block* B, Inst*& root, i64& modOff, u64& align, u32 depth = 6);
// whether accesses of sizes szA, szB and TBAA classes tcA, tcB at addresses a, b in block B may alias
bool mayAliasBlock(const IRModule& M, Block* B, Inst* a, u32 szA, u8 tcA, Inst* b, u32 szB, u8 tcB);
