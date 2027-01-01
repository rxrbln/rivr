// rivr - splits integers wider than the target's word into words
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Every IT_I64 value becomes a lo/hi pair of halves; on 16-bit targets the
// halves are IT_I32, which a second pass splits into words along with the
// program's own IT_I32 values: a recursive expansion. Products take the
// schoolbook method on halves (Knuth, TAOCP vol. 2, 4.3.1, algorithm M).
// Operations without a short sequence of half operations (division,
// conversions to and from floats) call the runtime helpers of the builtin
// prelude; targets with FT_FCVT64 keep the conversions on word pairs.
#include "fold.h"
#include "simplify.h"

namespace {

struct Halves {
  static constexpr bool zeroInit = true;
  Inst* lo = nullptr;
  Inst* hi = nullptr;
};

struct Legalizer : Rewriter {
  u8 WT, HT;           // the type split, and the type of its halves
  u32 H, lgH;          // bits of a half, log2
  bool hiFirst;        // the high half at the lower address
  bool doubles;        // an f128 is the sum of two doubles, the first the high half
  u32 pairSlot = ~0u;  // for helper results through memory
  Vec<Halves> parts;   // by instruction id
  Vec<i64> resIdx;     // new CallRes slot index by instruction id

  Legalizer(IRModule& m, IRFunc* fn, u8 wt, u8 ht) : Rewriter(m, fn), WT(wt), HT(ht) {
    H = wt == IT_F128 ? 64 : intBits(wt, m.wordBits) / 2;
    lgH = H == 32 ? 5 : 4;
    doubles = ht == IT_F64;
    hiFirst = m.bigEndian || doubles;
  }
  // (of an f128 the only constant is 0)
  i64 high(i64 v) const { return H < 64 ? v >> H : 0; }

  Inst* kw(i64 v) { return konst(IT_W, v); }
  Inst* kh(i64 v) { return konst(HT, v); }
  Inst* h(Op op, Inst* a, Inst* b = nullptr) { return mk(op, HT, a, b); }
  Inst* w(Op op, Inst* a, Inst* b = nullptr) { return mk(op, IT_W, a, b); }
  // a word (a flag, a mask) as a half
  RIVR_NOINLINE Inst* toH(Inst* x, bool sign) {
    if (HT == IT_W)
      return x;
    Inst* e = h(Op::Ext64, x);
    e->sign = sign;
    return e;
  }

  RIVR_NOINLINE void setPair(Inst* old, Inst* lo, Inst* hi) {
    if (parts.n <= old->id)
      parts.resize(old->id + 1);
    parts[old->id] = Halves{lo, hi};
  }
  RIVR_NOINLINE Halves P(Inst* v) {
    if (v->op == Op::Const && v->ty == WT)
      return Halves{kh(v->imm), kh(high(v->imm))};
    if (v->id >= parts.n || !parts[v->id].lo)
      fatal("internal: wide value used before its definition");
    return parts[v->id];
  }
  // the low word of an integer
  RIVR_NOINLINE Inst* word(Inst* v) {
    if (v->ty == IT_W)
      return v;
    Inst* x = v->ty == WT ? P(v).lo : v;
    return x->ty == IT_W ? x : w(Op::Trunc64, x);
  }
  RIVR_NOINLINE u32 helper(const char* a, const char* b = "", const char* c = "") {
    char buf[40];
    int n = snprintf(buf, sizeof(buf), "%s%s%s", a, b, c);
    return helperFunc(M, std::string_view(buf, (size_t)n));
  }
  // libgcc's mode suffix of the split type
  const char* mode() const { return H == 32 ? "di" : "si"; }

  // call with wide arguments split, a wide result split into Call and CallRes
  RIVR_NOINLINE Inst* call(u32 fn, Inst* const* args, u32 n, u8 ty, Inst* old, Inst* templ) {
    Vec<Inst*> words;
    for (u32 j = 0; j < n; j++)
      if (args[j]->ty == WT) {
        Halves p = P(args[j]);
        words.push(doubles ? p.hi : p.lo);
        words.push(doubles ? p.lo : p.hi);
      } else
        words.push(args[j]);
    Inst* c = mk(templ ? templ->op : Op::Call, ty == WT ? HT : ty);
    c->imm = fn;
    c->aux = templ ? templ->aux : 0;
    c->vol = templ ? templ->vol : false;
    for (Inst* a : words)
      addArg(c, a);
    // the result in pieces, CallRes may become dead
    if (ty == WT) {
      c->aux = 1;
      Inst* second = mk(Op::CallRes, HT, c);
      second->imm = 1;
      setPair(old, doubles ? second : c, doubles ? c : second);
    }
    return c;
  }
  RIVR_NOINLINE Inst* callHelper(const char* a, const char* b, const char* c, Inst* old, u8 ty) {
    return call(helper(a, b, c), old->args.p, old->args.n, ty, old, nullptr);
  }

  // whether a count (modulo 2H) reaches the high half: selects on its bit H,
  // or a mask of that bit
  struct Reach {
    Inst *flag = nullptr, *mask = nullptr;
  };
  RIVR_NOINLINE Reach reach(Inst* s) {
    Reach r;
    if (!(knownZeroBits(s, M.wordBits) >> lgH & 1) && (M.features & FT_SELECT) && HT == IT_W) {
      Inst* _h0 = kw(0);
      r.flag = w(Op::Ne, w(Op::And, s, kw(H)), _h0);
    } else if (!(knownZeroBits(s, M.wordBits) >> lgH & 1)) {
      Inst* _h1 = kw(M.wordBits - 1);
      r.mask = w(Op::ShrA, w(Op::Shl, s, kw(M.wordBits - 1 - lgH)), _h1);
    }
    return r;
  }
  // where it does yes, else no
  Inst* pick(const Reach& r, Inst* yes, Inst* no) {
    if (r.flag) {
      Inst* x = h(Op::Select, r.flag, yes);
      addArg(x, no);
      return x;
    }
    if (!r.mask)
      return no;
    Inst* m = toH(r.mask, true);
    return no->op == Op::Const ? h(Op::And, yes, m) : yes->op == Op::Const ? h(Op::And, no, h(Op::Not, m))
                                                                           : h(Op::Xor, no, h(Op::And, h(Op::Xor, no, yes), m));
  }

  // the count is a word, lowering truncates it
  RIVR_NOINLINE void rotate(Inst* i) {
    Halves x = P(i->args[0]);
    Inst* amt = i->args[1];
    bool right = i->op == Op::RotR;
    if (amt->op == Op::Const) {
      u32 s = (u32)amt->imm & (2 * H - 1);
      if (right)
        s = (2 * H - s) & (2 * H - 1);
      Inst *lo = x.lo, *hi = x.hi;
      if (s >= H) {
        std::swap(lo, hi);
        s -= H;
      }
      if (!s) {
        setPair(i, lo, hi);
        return;
      }
      Inst* _h0 = h(Op::ShrL, lo, kw(H - s));
      Inst* _h1 = h(Op::Or, h(Op::Shl, hi, kw(s)), _h0);
      Inst* _h2 = h(Op::ShrL, hi, kw(H - s));
      setPair(i, h(Op::Or, h(Op::Shl, lo, kw(s)), _h2),
              _h1);
      return;
    }
    // branchless: swap the halves when s >= H, then a funnel shift by s mod H
    Inst* s = word(amt);
    if (right)
      s = w(Op::Neg, s);
    Reach r = reach(s);
    Inst *lo = x.lo, *hi = x.hi;
    if (r.flag) {
      lo = pick(r, x.hi, x.lo);
      hi = pick(r, x.lo, x.hi);
    } else if (r.mask) {
      Inst* _h3 = toH(r.mask, true);
      Inst* d = h(Op::And, h(Op::Xor, lo, hi), _h3);
      lo = h(Op::Xor, lo, d);
      hi = h(Op::Xor, hi, d);
    }
    Inst* t = w(Op::And, s, kw(H - 1));
    Inst* inv = w(Op::Xor, t, kw(H - 1));  // H - 1 - t, x >> (H - t) is (x >> 1) >> (H - 1 - t)
    Inst* _h4 = h(Op::ShrL, h(Op::ShrL, lo, kw(1)), inv);
    Inst* _h5 = h(Op::Or, h(Op::Shl, hi, t), _h4);
    Inst* _h6 = h(Op::ShrL, h(Op::ShrL, hi, kw(1)), inv);
    setPair(i, h(Op::Or, h(Op::Shl, lo, t), _h6),
            _h5);
  }

  RIVR_NOINLINE Halves shiftK(Op op, Halves a, u32 s) {
    s &= 2 * H - 1;
    if (!s)
      return a;
    if (op == Op::Shl) {
      if (s >= H)
        return Halves{kh(0), h(Op::Shl, a.lo, kw(s - H))};
      Inst* _h0 = h(Op::ShrL, a.lo, kw(H - s));
      Inst* hi = h(Op::Or, h(Op::Shl, a.hi, kw(s)), _h0);
      return Halves{h(Op::Shl, a.lo, kw(s)), hi};
    }
    if (s >= H)
      return Halves{h(op, a.hi, kw(s - H)), op == Op::ShrA ? h(Op::ShrA, a.hi, kw(H - 1)) : kh(0)};
    Inst* _h1 = h(Op::Shl, a.hi, kw(H - s));
    Inst* lo = h(Op::Or, h(Op::ShrL, a.lo, kw(s)), _h1);
    return Halves{lo, h(op, a.hi, kw(s))};
  }
  RIVR_NOINLINE Halves addSub(Op op, Halves x, Halves y) {
    Inst* lo = h(op, x.lo, y.lo);
    // the carry against a variable y: x, often the loop-carried sum, dies at the add
    Inst* carry = op == Op::Add ? w(Op::LtU, lo, y.lo->op == Op::Const ? x.lo : y.lo) : w(Op::LtU, x.lo, y.lo);
    Inst* c = toH(carry, false);
    return Halves{lo, h(op, h(op, x.hi, y.hi), c)};
  }
  RIVR_NOINLINE Halves negate(Halves x) {
    Inst* lo = h(Op::Neg, x.lo);
    Inst* borrow = toH(w(Op::Ne, x.lo, kh(0)), false);
    return Halves{lo, h(Op::Sub, h(Op::Neg, x.hi), borrow)};
  }
  RIVR_NOINLINE Halves andK(Halves x, i64 m) { return Halves{h(Op::And, x.lo, kh(m)), h(Op::And, x.hi, kh(m >> H))}; }

  // by a constant power of two or its negation: masks and shifts, as
  // expand.cc's divConst on words; false for other divisors
  RIVR_NOINLINE bool divPow2(Inst* i) {
    Inst* b = i->args[1];
    if (b->op != Op::Const)
      return false;
    bool sign = i->op == Op::DivS || i->op == Op::RemS, rem = i->op == Op::RemS || i->op == Op::RemU;
    u32 n = 2 * H;
    u64 m = n < 64 ? (1ull << n) - 1 : ~0ull, c = (u64)b->imm & m;
    bool neg = sign && c >> (n - 1) & 1;
    u64 ad = neg ? (0 - c) & m : c;
    if (!c || (ad & (ad - 1)))
      return false;
    Halves a = P(i->args[0]), r;
    u32 sh = (u32)__builtin_ctzll(ad);
    if (!sign)
      r = rem ? andK(a, (i64)(c - 1)) : shiftK(Op::ShrL, a, sh);
    else if (!sh)
      r = rem ? Halves{kh(0), kh(0)} : neg ? negate(a)
                                           : a;
    else {
      // round toward zero: add |d| - 1 to negative dividends first
      Halves t = addSub(Op::Add, a, shiftK(Op::ShrL, sh == 1 ? a : shiftK(Op::ShrA, a, n - 1), n - sh));
      r = rem ? addSub(Op::Sub, a, andK(t, (i64)(0 - ad))) : shiftK(Op::ShrA, t, sh);
      if (!rem && neg)
        r = negate(r);
    }
    setPair(i, r.lo, r.hi);
    return true;
  }

  RIVR_NOINLINE void shift(Inst* i) {
    Halves a = P(i->args[0]);
    Inst* amt = i->args[1];
    Op op = i->op;
    bool ar = op == Op::ShrA;
    if (amt->op == Op::Const) {
      u32 s = (u32)amt->imm & (2 * H - 1);
      if (op != Op::Shl && s > 0 && s < H && hasRealUser(i)) {
        bool narrow = true;
        u64 lim = 1ull << (H - s);
        for (Inst* u : i->users)
          if (!u->dead && u->op != Op::DbgValue &&
              !(u->op == Op::And && u->args[1]->op == Op::Const && (u64)u->args[1]->imm < lim) &&
              !(u->op == Op::ZExt && (u32)u->imm + s <= H)) {
            narrow = false;
            break;
          }
        if (narrow) {
          Inst* _h0 = kh(0);
          setPair(i, h(Op::ShrL, a.lo, kw(s)), _h0);
          return;
        }
      }
      Halves r = shiftK(op, a, (u32)amt->imm);
      setPair(i, r.lo, r.hi);
      return;
    }
    // branchless: both halves by t = s mod H, then those of a count from H on
    Inst* s = word(amt);
    Reach r = reach(s);
    Inst* t = w(Op::And, s, kw(H - 1));
    Inst* inv = w(Op::Xor, t, kw(H - 1));  // H - 1 - t
    if (op == Op::Shl) {
      Inst* los = h(Op::Shl, a.lo, t);
      Inst* _h1 = h(Op::ShrL, h(Op::ShrL, a.lo, kw(1)), inv);
      Inst* his = h(Op::Or, h(Op::Shl, a.hi, t), _h1);
      Inst* _h2 = pick(r, los, his);
      setPair(i, pick(r, kh(0), los), _h2);
      return;
    }
    Inst* his = h(op, a.hi, t);
    Inst* _h3 = h(Op::Shl, h(Op::Shl, a.hi, kw(1)), inv);
    Inst* los = h(Op::Or, h(Op::ShrL, a.lo, t), _h3);
    // the sign: the mask's count H - 1 more shifts it in
    Inst* hi = !ar      ? pick(r, kh(0), his)
               : r.mask ? h(Op::ShrA, his, w(Op::And, r.mask, kw(H - 1)))
                        : pick(r, h(Op::ShrA, a.hi, kw(H - 1)), his);
    setPair(i, pick(r, his, los), hi);
  }

  RIVR_NOINLINE Inst* compare(Inst* i) {
    Halves a = P(i->args[0]), b = P(i->args[1]);
    switch (i->op) {
    case Op::Eq:
    case Op::Ne: {
      Inst* _h0 = kh(0);
      Inst* _h1 = h(Op::Xor, a.hi, b.hi);
      return w(i->op, h(Op::Or, h(Op::Xor, a.lo, b.lo), _h1), _h0);
    }
    default: {
      Op hiLt = i->op == Op::LtS || i->op == Op::LeS ? Op::LtS : Op::LtU;
      Op loOp = i->op == Op::LtS || i->op == Op::LtU ? Op::LtU : Op::LeU;
      Inst* lt = w(hiLt, a.hi, b.hi);
      Inst* eq = w(Op::Eq, a.hi, b.hi);
      return w(Op::Or, lt, w(Op::And, eq, w(loOp, a.lo, b.lo)));
    }
    }
  }

  // the high half of the product of two wide values: the four half
  // products with their carries (algorithm M for two digits)
  RIVR_NOINLINE void mulHigh(Inst* i) {
    Halves a = P(i->args[0]), b = P(i->args[1]);
    Inst* t = h(Op::MulHU, a.lo, b.lo);
    Inst* s1 = h(Op::Add, t, h(Op::Mul, a.hi, b.lo));
    Inst* s2 = h(Op::Add, s1, h(Op::Mul, a.lo, b.hi));
    Inst* _h0 = w(Op::LtU, s2, s1);
    Inst* c = w(Op::Add, w(Op::LtU, s1, t), _h0);
    Inst* q = h(Op::Mul, a.hi, b.hi);
    Inst* r0 = h(Op::Add, q, h(Op::MulHU, a.hi, b.lo));
    Inst* r1 = h(Op::Add, r0, h(Op::MulHU, a.lo, b.hi));
    Inst* r2 = h(Op::Add, r1, toH(c, false));
    Inst* _h1 = w(Op::LtU, r2, r1);
    Inst* _h2 = w(Op::LtU, r1, r0);
    Inst* k = w(Op::Add, w(Op::Add, w(Op::LtU, r0, q), _h2), _h1);
    Inst* _h3 = toH(k, false);
    setPair(i, r2, h(Op::Add, h(Op::MulHU, a.hi, b.hi), _h3));
  }

  // byte order decides which half is the high one
  RIVR_NOINLINE void load(Inst* i) {
    Inst* a = i->args[0];
    Inst* a2 = w(Op::Add, a, kw(H / 8));
    Inst *first = h(Op::Load, a), *second = h(Op::Load, a2);
    first->size = second->size = (u8)(H / 8);
    first->vol = second->vol = i->vol;
    first->aux = second->aux = i->aux;
    first->tc = second->tc = i->tc;
    if (hiFirst)
      setPair(i, second, first);
    else
      setPair(i, first, second);
  }
  RIVR_NOINLINE void store(Inst* i) {
    Inst* a = i->args[0];
    Halves v = P(i->args[1]);
    Inst* a2 = w(Op::Add, a, kw(H / 8));
    Inst* s1 = mk(Op::Store, IT_VOID, a, hiFirst ? v.hi : v.lo);
    Inst* s2 = mk(Op::Store, IT_VOID, a2, hiFirst ? v.lo : v.hi);
    s1->size = s2->size = (u8)(H / 8);
    s1->vol = s2->vol = i->vol;
    s1->aux = s2->aux = i->aux;
    s1->tc = s2->tc = i->tc;
  }

  // a float of the split width loaded only for its bits is loaded as
  // halves, without a float register (the 68881 converts on loading,
  // signaling NaNs become quiet); debug values are no users
  RIVR_NOINLINE bool wordsLoad(Inst* i) {
    if (i->op != Op::Load || !isFloatTy(i->ty) || floatBits(i->ty) != 2 * H || i->vol)
      return false;
    u32 n = 0;
    for (Inst* u : i->users) {
      if (u->op == Op::DbgValue)
        continue;
      if (u->op != Op::Bitcast || u->ty != WT)
        return false;
      n++;
    }
    return n;
  }
  // a float whose halves are known (its loaded halves, or the pair it is
  // made of): its bits as an integer are those, without the round trip
  bool wordsOf(Inst* i) { return isFloatTy(i->ty) && i->id < parts.n && parts[i->id].lo; }
  RIVR_NOINLINE bool usesWide(Inst* i) {
    if (i->ty == WT)
      return true;
    if (i->op == Op::CallRes && i->id < resIdx.n && resIdx[i->id] != i->imm)
      return true;
    for (Inst* a : i->args)
      if (a->ty == WT)
        return true;
    return false;
  }
  // a conversion between a float and an integer of two words the target
  // keeps as an operation (FT_FCVT64)
  bool cvt(u8 ft) {
    return (M.features & FT_FCVT64) && HT == IT_W && (ft == IT_F32 || ft == IT_F64 || ft == IT_F128);
  }

  // integers of two words to and from an f128 of 64 or more bits, exactly, in
  // 32-bit halves: x = hi 2^32 + lo
  RIVR_NOINLINE Inst* wordF(Inst* x, bool sign) {
    Inst* r = mk(Op::IToF, IT_F128, x);
    r->sign = sign;
    return r;
  }
  RIVR_NOINLINE Inst* scaleF(Inst* x, bool up) {
    return mk(Op::FMul, IT_F128, x, mk(Op::FConv, IT_F128, konst(IT_F32, up ? 0x4F800000 : 0x2F800000)));
  }
  RIVR_NOINLINE void fix(Inst* i, Inst* x) {
    Inst* a = i->sign ? mk(Op::FAbs, IT_F128, x) : x;
    Halves r;
    r.hi = w(Op::FToI, scaleF(a, false));
    r.lo = w(Op::FToI, mk(Op::FSub, IT_F128, a, scaleF(wordF(r.hi, false), true)));
    if (i->sign) {
      Inst* m = w(Op::Neg, w(Op::FLt, x, mk(Op::FConv, IT_F128, konst(IT_F32, 0))));
      r = addSub(Op::Sub, {w(Op::Xor, r.lo, m), w(Op::Xor, r.hi, m)}, {m, m});
    }
    setPair(i, r.lo, r.hi);
  }

  // --- f128 as two 64-bit integers or two doubles, the arithmetic in comp/quad.cc ---

  RIVR_NOINLINE Inst* quadCall(const char* name, Inst* const* args, u32 n, u8 ty, Inst* old) {
    u32 fn = helperFunc(M, name);
    if (ty != WT || !M.funcs[fn]->sret)
      return call(fn, args, n, ty, old, nullptr);
    // two i64 of 32-bit targets
    if (pairSlot == ~0u) {
      pairSlot = f->slots.n;
      f->slots.push(Slot{16, 8});
    }
    Inst* s = mk(Op::Slot, IT_W);
    s->imm = pairSlot;
    Vec<Inst*> as;
    as.push(s);
    for (u32 k = 0; k < n; k++)
      as.push(args[k]);
    call(fn, as.p, as.n, IT_VOID, old, nullptr);
    Inst *lo = h(Op::Load, s), *hi = h(Op::Load, w(Op::Add, s, kw(8)));
    lo->size = hi->size = 8;
    setPair(old, lo, hi);
    return nullptr;
  }
  RIVR_NOINLINE Inst* quadCmp(Inst* i) { return quadCall("__rv_qcmp", i->args.p, 2, IT_W, i); }
  // false: an operation on values of any type
  RIVR_NOINLINE bool quad(Inst* i, Inst*& r) {
    Inst* a = i->args.n ? i->args[0] : nullptr;
    const u8 I64 = M.wordBits == 64 ? (u8)IT_W : (u8)IT_I64;
    r = nullptr;
    switch (i->op) {
    case Op::FNeg:
    case Op::FAbs: {
      Halves x = P(a);
      bool neg = i->op == Op::FNeg;
      if (doubles && neg) {
        Inst* _h0 = h(Op::FNeg, x.hi);
        setPair(i, h(Op::FNeg, x.lo), _h0);
      } else if (doubles)
        quadCall("__rv_qabs", &a, 1, WT, i);
      else
        setPair(i, x.lo, h(neg ? Op::Xor : Op::And, x.hi, kh(neg ? INT64_MIN : INT64_MAX)));
      return true;
    }
    case Op::FAdd: quadCall("__rv_qadd", i->args.p, 2, WT, i); return true;
    case Op::FSub: quadCall("__rv_qsub", i->args.p, 2, WT, i); return true;
    case Op::FMul: quadCall("__rv_qmul", i->args.p, 2, WT, i); return true;
    case Op::FDiv: quadCall("__rv_qdiv", i->args.p, 2, WT, i); return true;
    // 0 less, 1 equal, 2 greater, 3 unordered
    case Op::FEq: {
      Inst* _h0 = kw(1);
      r = w(Op::Eq, quadCmp(i), _h0);
      return true;
    }
    case Op::FNe: {
      Inst* _h0 = kw(1);
      r = w(Op::Ne, quadCmp(i), _h0);
      return true;
    }
    case Op::FLt: {
      Inst* _h0 = kw(0);
      r = w(Op::Eq, quadCmp(i), _h0);
      return true;
    }
    case Op::FLe: {
      Inst* _h0 = kw(1);
      r = w(Op::LeU, quadCmp(i), _h0);
      return true;
    }
    case Op::FMin:
    case Op::FMax: {
      if (doubles) {
        Inst* as[3] = {a, i->args[1], kw(i->imm)};
        quadCall(i->op == Op::FMin ? "__rv_qmin" : "__rv_qmax", as, 3, WT, i);
        return true;
      }
      bool isMin = i->op == Op::FMin;
      Inst* c = quadCmp(i);
      Halves x = P(a), y = P(i->args[1]);
      if (i->imm == FMM_ORD) {
        Inst* _h0 = kw(isMin ? 0 : 2);
        Inst* cond = w(Op::Eq, c, _h0);
        Inst *lo = h(Op::Select, cond, x.lo), *hi = h(Op::Select, cond, x.hi);
        addArg(lo, y.lo);
        addArg(hi, y.hi);
        setPair(i, lo, hi);
        return true;
      }
      bool propNan = i->imm == FMM_IEEE;
      Inst* eqOp = kw(3);
      Inst* aArgs[2] = {a, a};
      Inst* aNan = w(Op::Eq, quadCall("__rv_qcmp", aArgs, 2, IT_W, i), eqOp);
      auto selPair = [&](Inst* cond, Inst* tLo, Inst* tHi, Inst* fLo, Inst* fHi, Inst*& oLo, Inst*& oHi) {
        oLo = h(Op::Select, cond, tLo);
        addArg(oLo, fLo);
        oHi = h(Op::Select, cond, tHi);
        addArg(oHi, fHi);
      };
      Inst *nLo, *nHi, *rLo, *rHi, *r2Lo, *r2Hi, *r3Lo, *r3Hi;
      selPair(aNan, propNan ? x.lo : y.lo, propNan ? x.hi : y.hi, propNan ? y.lo : x.lo, propNan ? y.hi : x.hi, nLo, nHi);
      Inst* eLo = h(isMin ? Op::Or : Op::And, x.lo, y.lo);
      Inst* eHi = h(isMin ? Op::Or : Op::And, x.hi, y.hi);
      selPair(w(Op::Eq, c, eqOp), nLo, nHi, eLo, eHi, rLo, rHi);
      selPair(w(Op::Eq, c, kw(isMin ? 2 : 0)), y.lo, y.hi, rLo, rHi, r2Lo, r2Hi);
      selPair(w(Op::Eq, c, kw(isMin ? 0 : 2)), x.lo, x.hi, r2Lo, r2Hi, r3Lo, r3Hi);
      setPair(i, r3Lo, r3Hi);
      return true;
    }
    case Op::FConv:
      if (doubles && i->ty == IT_F64) {
        r = P(a).hi;
        return true;
      }
      if (i->ty != WT) {
        r = quadCall(i->ty == IT_F32 ? "__rv_q_to_f32" : "__rv_q_to_f64", &a, 1, i->ty, i);
        return true;
      }
      if (a->ty != IT_F64)
        a = mk(Op::FConv, IT_F64, a);
      if (doubles) {
        setPair(i, kh(0), a);
        return true;
      }
      quadCall("__rv_f64_to_q", &a, 1, WT, i);
      return true;
    case Op::IToF:
      if (a->ty != I64) {
        a = mk(Op::Ext64, I64, a);
        a->sign = i->sign;
      }
      quadCall(i->sign ? "__rv_i64_to_q" : "__rv_u64_to_q", &a, 1, WT, i);
      return true;
    case Op::FToI:
      r = quadCall(i->sign ? "__rv_q_to_i64" : "__rv_q_to_u64", &a, 1, I64, i);
      if (i->ty != I64)
        r = mk(Op::Trunc64, i->ty, r);
      return true;
    default: return false;
    }
  }

  // returns the replacement for a narrower or float result, or null
  RIVR_NOINLINE Inst* expand(Inst* i) {
    Inst* a = i->args.n ? i->args[0] : nullptr;
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    const char* sfx = mode();
    if (Inst * r; WT == IT_F128 && quad(i, r))
      return r;
    switch (i->op) {
    case Op::Const: {
      Inst* _h0 = kh(high(i->imm));
      setPair(i, kh(i->imm), _h0);
    }
      return nullptr;
    case Op::Arg: {
      Inst *lo = h(Op::Arg, nullptr), *hi = h(Op::Arg, nullptr);
      u32 at = i->aux ? 2 * (i->aux - 1) : 0;
      lo->imm = hi->imm = i->imm;
      lo->aux = at + 1;
      hi->aux = at + 2;
      setPair(i, lo, hi);
      return nullptr;
    }
    case Op::CallRes: {
      Inst* c = a->ty == WT ? P(a).lo : a;
      i64 idx = i->id < resIdx.n ? resIdx[i->id] : i->imm;
      if (i->ty != WT) {
        Inst* r = mk(Op::CallRes, i->ty, c);
        r->imm = idx;
        return r;
      }
      Inst *lo = h(Op::CallRes, c), *hi = h(Op::CallRes, c);
      lo->imm = idx;
      hi->imm = idx + 1;
      setPair(i, lo, hi);
      return nullptr;
    }
    case Op::Add:
    case Op::Sub: {
      Halves _h1 = P(b);
      Halves r = addSub(i->op, P(a), _h1);
      setPair(i, r.lo, r.hi);
      return nullptr;
    }
    case Op::Mul: {
      // without multiplication there is no MulHU either, but in the target's
      // own helper of the product, whose word products it selects itself,
      // and by a constant with multiply steps (FT_MULSTEP)
      // FT_MULDIV64: variables by the backend's inline helper call
      const char* mulName = H == 32 ? "__muldi3" : "__mulsi3";
      bool k = a->op == Op::Const || b->op == Op::Const, steps = (M.features & FT_MULSTEP) && k;
      bool wide = (M.features & FT_MULDIV64) && !k && S(f->name) != std::string_view(mulName);
      if ((!(M.features & FT_MUL) && !steps && !(M.ownHelpers && S(f->name) == std::string_view(mulName))) || wide) {
        callHelper(mulName, "", "", i, WT);
        return nullptr;
      }
      Halves x = P(a), y = P(b);
      // of words with their signs: a signed high product, without the cross products
      auto isSign = [&](const Halves& v) {
        return v.hi->op == Op::ShrA && v.hi->args[0] == v.lo && v.hi->args[1]->op == Op::Const && v.hi->args[1]->imm == H - 1;
      };
      if ((M.features & FT_MULHS) && HT == IT_W && isSign(x) && isSign(y)) {
        Inst* lo = h(Op::Mul, x.lo, y.lo);
        setPair(i, lo, h(Op::MulHS, x.lo, y.lo));
        return nullptr;
      }
      Inst* _h2 = h(Op::Mul, x.hi, y.lo);
      Inst* cross = h(Op::Add, h(Op::Mul, x.lo, y.hi), _h2);
      Inst* _h3 = h(Op::Add, h(Op::MulHU, x.lo, y.lo), cross);
      setPair(i, h(Op::Mul, x.lo, y.lo), _h3);
      return nullptr;
    }
    case Op::MulHU: mulHigh(i); return nullptr;
    // a select of wide values selects each half on the word condition
    case Op::Select: {
      Halves x = P(b), y = P(i->args[2]);
      Inst *lo = h(Op::Select, a, x.lo), *hi = h(Op::Select, a, x.hi);
      addArg(lo, y.lo);
      addArg(hi, y.hi);
      setPair(i, lo, hi);
      return nullptr;
    }
    case Op::And:
    case Op::Or:
    case Op::Xor: {
      Halves x = P(a), y = P(b);
      Inst* _h4 = h(i->op, x.hi, y.hi);
      setPair(i, h(i->op, x.lo, y.lo), _h4);
      return nullptr;
    }
    case Op::Not: {
      Halves x = P(a);
      Inst* _h5 = h(Op::Not, x.hi);
      setPair(i, h(Op::Not, x.lo), _h5);
      return nullptr;
    }
    case Op::Neg: {
      Halves r = negate(P(a));
      setPair(i, r.lo, r.hi);
      return nullptr;
    }
    case Op::Shl:
    case Op::ShrL:
    case Op::ShrA:
      // a narrower shift by a wide amount only needs its low word
      if (i->ty != WT)
        return mk(i->op, i->ty, a, word(b));
      shift(i);
      return nullptr;
    case Op::RotL:
    case Op::RotR:
      if (i->ty != WT) {
        Inst* r = mk(i->op, i->ty, i->args[0], word(i->args[1]));
        r->imm = i->imm;
        return r;
      }
      rotate(i);
      return nullptr;
    // Clz: the high half's, plus the low half's when the high half is 0
    case Op::Clz:
    case Op::Ctz:
    case Op::Popcnt:
    case Op::Bswap:
    case Op::BitRev: {
      Halves x = P(a);
      if (i->imm > 0 && (u64)i->imm <= H) {
        Inst* lo = h(i->op, x.lo);
        lo->imm = i->imm;
        if (i->op == Op::Clz || i->op == Op::Ctz)
          lo->sign = i->sign;
        setPair(i, lo, kh(0));
        return nullptr;
      }
      bool clz = i->op == Op::Clz;
      // where counting 0 costs more: one count, of the first half that is not 0
      if ((clz || i->op == Op::Ctz) && (!(M.features & (clz ? FT_CLZ : FT_CTZ)) || (M.features & FT_CLZNZ))) {
        Inst *near = clz ? x.hi : x.lo, *far = clz ? x.lo : x.hi;
        Inst* z = w(Op::Eq, near, kh(0));
        Inst* m = toH(w(Op::Neg, z), true);
        Inst* half = h(i->op, h(Op::Or, near, h(Op::And, far, m)));
        half->imm = H;
        half->sign = i->sign;
        Inst* over = h(Op::And, m, kh(H));
        Inst* zero = kh(0);
        setPair(i, h(Op::Add, half, over), zero);
        return nullptr;
      }
      Inst *lo = h(i->op, x.lo), *hi = h(i->op, x.hi);
      lo->imm = hi->imm = H;
      if (i->op == Op::Bswap || i->op == Op::BitRev)
        setPair(i, hi, lo);
      else if (i->op == Op::Popcnt) {
        Inst* _h6 = kh(0);
        setPair(i, h(Op::Add, lo, hi), _h6);
      } else {
        Inst* z = w(Op::Eq, clz ? x.hi : x.lo, kh(0));
        Inst* _h7 = kh(0);
        setPair(i, h(Op::Add, clz ? hi : lo, h(Op::And, toH(w(Op::Neg, z), true), clz ? lo : hi)), _h7);
      }
      return nullptr;
    }
    case Op::Crc32: {
      if (WT == IT_I64) {
        Halves x = P(b);
        u8 half = (u8)(H / 8);
        Inst* c1 = mk(Op::Crc32, HT, a, x.lo);
        c1->size = i->size <= half ? i->size : half;
        c1->aux = i->aux;
        if (i->size <= half)
          return c1;
        Inst* c2 = mk(Op::Crc32, HT, c1, x.hi);
        c2->size = (u8)(i->size - half);
        c2->aux = i->aux;
        return c2;
      }
      // 16-bit target: expand 32-bit CRC step over word pairs via the 256-entry table
      Halves crc = P(a);
      Halves val = b->ty == WT ? P(b) : Halves{b, nullptr};
      Inst* tbl = mk(Op::Global, IT_W);
      tbl->imm = crc32Table(M, i->aux != 0);
      for (u32 j = 0; j < i->size; j++) {
        Inst* half = j < 2 ? val.lo : val.hi;
        Inst* byte = (j & 1) ? w(Op::ShrL, half, kw(8)) : half;
        Inst* _h8 = kw(0xff);
        Inst* idx = w(Op::And, w(Op::Xor, crc.lo, byte), _h8);
        Inst* addr = w(Op::Add, tbl, w(Op::Shl, idx, kw(2)));
        Inst* a0 = mk(Op::Load, IT_W, addr);
        a0->size = 2;
        Inst* a1 = mk(Op::Load, IT_W, w(Op::Add, addr, kw(2)));
        a1->size = 2;
        Inst *eLo = hiFirst ? a1 : a0, *eHi = hiFirst ? a0 : a1;
        Inst* _h9 = w(Op::Shl, crc.hi, kw(8));
        crc.lo = w(Op::Xor, w(Op::Or, w(Op::ShrL, crc.lo, kw(8)), _h9), eLo);
        crc.hi = w(Op::Xor, w(Op::ShrL, crc.hi, kw(8)), eHi);
      }
      setPair(i, crc.lo, crc.hi);
      return nullptr;
    }
    case Op::Clmul: {
      Halves x = P(a), y = P(b);
      Inst *ll = h(Op::Clmul, x.lo, y.lo), *llh = h(Op::ClmulH, x.lo, y.lo);
      Inst *lh = h(Op::Clmul, x.lo, y.hi), *hl = h(Op::Clmul, x.hi, y.lo);
      ll->imm = llh->imm = lh->imm = hl->imm = H;
      setPair(i, ll, h(Op::Xor, llh, h(Op::Xor, lh, hl)));
      return nullptr;
    }
    case Op::ClmulH: {
      Halves x = P(a), y = P(b);
      Inst *lhh = h(Op::ClmulH, x.lo, y.hi), *hlh = h(Op::ClmulH, x.hi, y.lo);
      Inst *hh = h(Op::Clmul, x.hi, y.hi), *hhh = h(Op::ClmulH, x.hi, y.hi);
      lhh->imm = hlh->imm = hh->imm = hhh->imm = H;
      setPair(i, h(Op::Xor, hh, h(Op::Xor, lhh, hlh)), hhh);
      return nullptr;
    }
    case Op::DivS:
    case Op::DivU:
    case Op::RemS:
    case Op::RemU: {
      if (divPow2(i))
        return nullptr;
      const char* name = i->op == Op::DivS ? "__div" : i->op == Op::DivU ? "__udiv"
                                                   : i->op == Op::RemS   ? "__mod"
                                                                         : "__umod";
      callHelper(name, sfx, "3", i, WT);
      return nullptr;
    }
    case Op::Eq:
    case Op::Ne:
    case Op::LtS:
    case Op::LeS:
    case Op::LtU:
    case Op::LeU: return compare(i);
    case Op::Ext64: {
      Inst* lo = a;
      if (a->ty != HT) {
        lo = h(Op::Ext64, a);
        lo->sign = i->sign;
      }
      setPair(i, lo, i->sign ? h(Op::ShrA, lo, kw(H - 1)) : kh(0));
      return nullptr;
    }
    case Op::Trunc64: {
      Inst* lo = P(a).lo;
      return i->ty == HT ? lo : mk(Op::Trunc64, i->ty, lo);
    }
    case Op::DbgValue:
    case Op::Ret: {
      Vec<Inst*> xs;
      for (Inst* x : i->args) {
        if (x->ty != WT && !(i->op == Op::DbgValue && x->op == Op::Load && wordsOf(x))) {
          xs.push(x);
          continue;
        }
        Halves p = P(x);
        xs.push(p.lo);
        xs.push(p.hi);
      }
      Inst* d = mk(i->op, IT_VOID);
      d->imm = i->imm;
      for (Inst* x : xs)
        addArg(d, x);
      return nullptr;
    }
    case Op::Load: load(i); return nullptr;
    case Op::Store: store(i); return nullptr;
    case Op::Call:
    case Op::CallInd: {
      Inst* c = call((u32)i->imm, i->args.p, i->args.n, i->ty, i, i);
      return i->ty == WT ? nullptr : c;
    }
    // float bits and a pair of halves through a stack slot, in memory order
    case Op::Bitcast: {
      if (i->ty == WT && wordsOf(a)) {
        Halves x = P(a);
        setPair(i, x.lo, x.hi);
        return nullptr;
      }
      u32 n = 2 * H / 8;
      Inst* s = mk(Op::Slot, IT_W);
      s->imm = f->slots.n;
      f->slots.push(Slot{n, n});
      Inst* s2 = w(Op::Add, s, kw(n / 2));
      if (i->ty == WT) {
        Inst* st = mk(Op::Store, IT_VOID, s, a);
        st->size = (u8)n;
        Inst *first = h(Op::Load, s), *second = h(Op::Load, s2);
        first->size = second->size = (u8)(n / 2);
        if (M.level)
          mk(Op::SlotEnd, IT_VOID)->imm = s->imm;
        if (hiFirst)
          setPair(i, second, first);
        else
          setPair(i, first, second);
        return nullptr;
      }
      Halves x = P(a);
      Inst* t1 = mk(Op::Store, IT_VOID, s, hiFirst ? x.hi : x.lo);
      Inst* t2 = mk(Op::Store, IT_VOID, s2, hiFirst ? x.lo : x.hi);
      t1->size = t2->size = (u8)(n / 2);
      Inst* l = mk(Op::Load, i->ty, s);
      l->size = (u8)n;
      if (M.level)
        mk(Op::SlotEnd, IT_VOID)->imm = s->imm;
      setPair(l, x.lo, x.hi);
      return l;
    }
    case Op::IToF: {
      bool f16 = i->ty == IT_F16;
      u8 dst = f16 ? (u8)IT_F32 : i->ty;
      Inst* r;
      if (cvt(dst)) {
        Halves x = P(a);
        r = mk(Op::IToF, dst, x.lo, x.hi);
        r->sign = i->sign;
      } else if (dst == IT_F128) {
        Halves x = P(a);
        Inst* _h0 = wordF(x.lo, false);
        r = mk(Op::FAdd, IT_F128, scaleF(wordF(x.hi, i->sign), true), _h0);
      } else {
        r = callHelper(i->sign ? "__float" : "__floatun", sfx, dst == IT_F32 ? "sf" : "df", i, dst);
      }
      return f16 ? mk(Op::FConv, IT_F16, r) : r;
    }
    case Op::FToI: {
      Inst* src = a->ty == IT_F16 ? mk(Op::FConv, IT_F32, a) : a;
      const char* fm = src->ty == IT_F32 ? "sf" : "df";
      if (cvt(src->ty)) {
        Inst *lo = h(Op::FToI, src), *hi = h(Op::FToI, src);
        lo->sign = hi->sign = i->sign;
        lo->imm = 1;
        hi->imm = 2;
        setPair(i, lo, hi);
        return nullptr;
      }
      if (src->ty == IT_F128) {
        fix(i, src);
        return nullptr;
      }
      call(helper(i->sign ? "__fix" : "__fixuns", fm, sfx), &src, 1, WT, i, nullptr);
      return nullptr;
    }
    case Op::AtomicRmw: {
      if (H != 32)
        fatal("internal: cannot legalize %u-bit '%s'", 2 * H, opName(i->op));
      if (i->imm == AO_LOAD) {  // load
        Inst* args[2] = {i->args[0], kw(5)};
        call(helper("__atomic_load_8"), args, 2, WT, i, nullptr);
        return nullptr;
      }
      const char* fn = i->imm == AO_ADD   ? "__atomic_fetch_add_8"
                       : i->imm == AO_OR  ? "__atomic_fetch_or_8"
                       : i->imm == AO_AND ? "__atomic_fetch_and_8"
                       : i->imm == AO_XOR ? "__atomic_fetch_xor_8"
                                          : "__atomic_exchange_8";
      Inst* args[3] = {i->args[0], i->args[1], kw(5)};
      call(helper(fn), args, 3, WT, i, nullptr);
      return nullptr;
    }
    case Op::AtomicCmpXchg: {
      if (H != 32)
        fatal("internal: cannot legalize %u-bit '%s'", 2 * H, opName(i->op));
      Inst* s = mk(Op::Slot, IT_W);
      s->imm = f->slots.n;
      f->slots.push(Slot{8, 8});
      Halves exp = P(i->args[1]);
      Inst* s2 = w(Op::Add, s, kw(4));
      Inst* t1 = mk(Op::Store, IT_VOID, s, hiFirst ? exp.hi : exp.lo);
      Inst* t2 = mk(Op::Store, IT_VOID, s2, hiFirst ? exp.lo : exp.hi);
      t1->size = t2->size = 4;
      Inst* args[5] = {i->args[0], s, i->args[2], kw(5), kw(5)};
      call(helper("__atomic_compare_exchange_8"), args, 5, IT_W, i, nullptr);
      Inst* l1 = h(Op::Load, s);
      Inst* l2 = h(Op::Load, s2);
      l1->size = l2->size = 4;
      if (M.level)
        mk(Op::SlotEnd, IT_VOID)->imm = s->imm;
      if (hiFirst)
        setPair(i, l2, l1);
      else
        setPair(i, l1, l2);
      return nullptr;
    }
    default: fatal("internal: cannot legalize %u-bit '%s'", 2 * H, opName(i->op));
    }
  }

  RIVR_NOINLINE void run() {
    Vec<Block*> rpo;
    reversePostorder(f, rpo);
    // phis first, their operands may be defined later in loops
    Vec<Inst*> phis;
    for (Block* b : rpo)
      for (Inst* i : b->insts)
        if (!i->dead && i->op == Op::Phi && i->ty == WT) {
          Inst* lo = f->newInst(Op::Phi, HT, b, i->loc);
          Inst* hi = f->newInst(Op::Phi, HT, b, i->loc);
          setPair(i, lo, hi);
          phis.push(i);
        }
    // and the halves of floats loaded for their bits, in their place
    for (Block* b : rpo) {
      cur = b;
      for (u32 k = 0; k < b->insts.n; k++) {
        Inst* i = b->insts[k];
        if (i->dead || !wordsLoad(i))
          continue;
        out.clear();
        loc = i->loc;
        load(i);
        for (u32 j = 0; j < out.n; j++)
          b->insts.insert(k + 1 + j, out[j]);
        k += out.n;
      }
    }
    // compute shifted CallRes slot indices from the callee's return types
    // so dead/removed CallRes instructions do not shift later pieces
    auto mapCallRes = [&](Inst* c, i64 imm) -> i64 {
      if (c->op != Op::Call && c->op != Op::CallInd)
        return imm;
      const Vec<u8>& rts = c->op == Op::CallInd ? M.sigs[(u32)c->imm].retTy : M.funcs[(u32)c->imm]->abi.retTy;
      i64 pre = 0, post = 0;
      for (u8 t : rts) {
        if (WT == IT_I64) {
          if (imm == pre)
            return post;
          pre += 1;
          post += t == IT_I64 ? 2 : 1;
        } else {
          u32 n = t == IT_I64 ? 2u : 1u;
          u32 w = t == IT_I64 || t == IT_I32 ? 2u : 1u;
          if (imm >= pre && imm < pre + n)
            return post + (imm - pre) * w;
          pre += n;
          post += n * w;
        }
      }
      return imm;
    };
    resIdx.resize(f->nextId);
    for (Block* b : rpo)
      for (Inst* i : b->insts)
        if (!i->dead && i->op == Op::CallRes)
          resIdx[i->id] = mapCallRes(i->args[0], i->imm);
    for (Block* b : rpo) {
      cur = b;
      out.clear();
      for (Inst* i : b->insts) {
        if (i->dead)
          continue;
        if (i->op == Op::Load && wordsOf(i)) {
          dead.push(i);
          continue;
        }
        if (i->op == Op::Phi && i->ty == WT) {
          out.push(parts[i->id].lo);
          out.push(parts[i->id].hi);
          dead.push(i);
          continue;
        }
        // the debug value of a double loaded as halves: those halves
        bool words = i->op == Op::DbgValue && i->args.n == 1 && i->args[0]->op == Op::Load && wordsOf(i->args[0]);
        if (!usesWide(i) && !words) {
          out.push(i);
          continue;
        }
        loc = i->loc;
        Inst* r = expand(i);
        if (r)
          replaceAllUses(i, r);
        dead.push(i);
      }
      place();
    }
    // constant phi operands get their halves in the entry block after Op::Arg
    Block* entry = f->blocks[0];
    u32 ins = 0;
    while (ins < entry->insts.n && entry->insts[ins]->op == Op::Arg)
      ins++;
    Vec<Inst*> ccache;
    auto entryK = [&](i64 v) {
      i64 cv = canonTy(v, HT, M.wordBits);
      for (Inst* c : ccache)
        if (c->imm == cv)
          return c;
      cur = entry;
      out.clear();
      loc = f->loc;
      Inst* c = kh(v);
      entry->insts.insert(ins++, c);
      ccache.push(c);
      return c;
    };
    for (Inst* p : phis)
      for (Inst* a : p->args) {
        Halves x = a->op == Op::Const ? Halves{entryK(a->imm), entryK(high(a->imm))} : P(a);
        addArg(parts[p->id].lo, x.lo);
        addArg(parts[p->id].hi, x.hi);
      }
    sweep();
  }
};

}  // namespace

void legalizeQuad(IRModule& m, IRFunc* f) {
  for (Block* b : f->blocks)
    for (Inst* i : b->insts)
      if (!i->dead && (i->ty == IT_F128 || (i->args.n && i->args[i->args.n - 1]->ty == IT_F128))) {
        Legalizer L(m, f, IT_F128, m.longDouble == RF_IBM ? (u8)IT_F64 : m.wordBits == 64 ? (u8)IT_W
                                                                                          : (u8)IT_I64);
        L.run();
        irCleanup(f);
        return;
      }
}

void legalize(IRModule& m, IRFunc* f) {
  // 64-bit integers into halves of 32 bits, those into words on 16-bit targets
  {
    Legalizer L(m, f, IT_I64, m.wordBits == 32 ? (u8)IT_W : (u8)IT_I32);
    L.run();
  }
  irCleanup(f);
  if (m.wordBits == 16) {
    Legalizer L(m, f, IT_I32, IT_W);
    L.run();
    irCleanup(f);
  }
}
