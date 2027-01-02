// rivr - loop vectorization for the target's vector unit
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// An element-wise loop, `while i < n { ... c[i] = f(a[i], b[i]) ...; i += 1 }`
// becomes a vector loop over the lanes of the target's vector unit (VecUnit).
// A body of several blocks without cycles is predicated (Allen, Kennedy,
// Porterfield and Warren, "Conversion of control dependence to data
// dependence", POPL 1983; block predicates as in Park and Schlansker, "On
// predicated execution", HP Labs 1991): each
// block runs for all lanes, under the lane mask of the paths reaching it, its
// phis become selects by the masks of their edges.
// - with partial vectors (RVV, SVE), strip-mined, the last step takes fewer
//   lanes and no scalar remainder is left:
//     while i < n { vl = VLen(n - i); vector body; i += vl }
// - with fixed width vectors (SSE, AVX, NEON, AltiVec, MMX), full vectors
//   while they fit, then the original loop for the remainder:
//     while i + lanes <= n { vector body; i += lanes }  scalar loop
// A check before the loop runs the scalar loop instead when arrays may
// overlap so that a store reaches a later element's load, or when the unit
// needs aligned accesses and the arrays are not congruent modulo the
// alignment (a CPU model that only prefers it: unaligned vector loops);
// congruent ones run scalar steps up to it first. Search loops that
// leave on lane conditions get a vector loop ahead of them (EarlyExit).
#include <cmath>
#include "opt.h"

#ifndef RIVR_NOINLINE
#if defined(__GNUC__) && !defined(__clang__)
#define RIVR_NOINLINE __attribute__((noinline, noclone))
#elif defined(__GNUC__)
#define RIVR_NOINLINE __attribute__((noinline))
#else
#define RIVR_NOINLINE
#endif
#endif

RIVR_NOINLINE u32 rodataGlobal(IRModule& M, Vec<u8>&& data, u32 align, std::string_view pfx) {
  u32 gi = 0;
  for (; gi < M.globals.n; gi++) {
    const Global& o = M.globals[gi];
    bool eq = o.sect == Global::RODATA && o.align >= align && o.data.n == data.n &&
              svSub(::S(o.name), 0, pfx.size()) == pfx;
    for (u32 k = 0; k < data.n && eq; k++)
      eq = o.data[k] == data[k];
    if (eq)
      return gi;
  }
  Global& o = M.globals.add();
  o.name = strtab.internf("%.*s%u", (int)pfx.size(), pfx.data(), gi);
  o.align = align;
  o.size = data.n;
  o.data = std::move(data);
  if (M.escapes.n)
    M.escapes.push((u8)0);
  return gi;
}

namespace {

constexpr u32 DOT_BYTES = 4;   // byte products per word in a four-way dot product
constexpr u32 ELEM_SIZES = 4;  // element sizes of 1, 2, 4 and 8 bytes, by log2
constexpr u32 SLP_BYTES = 16;  // the vectors of straight code (SLP)
constexpr u32 SLP_LANE = 4;    // their narrowest lanes

// a misaligned element: vector accesses need the elements' alignment, but where
// the target has misaligned accesses
bool offElem(const IRModule& M, const Inst* x) { return x->aux == 1 && !(M.features & FT_MISALIGNED); }

// A scalar cast truncates to a machine word before narrowing. On a wider
// machine prove a clamp (and optional bias) fits the packed conversion.
bool fitsI32(Inst* x) {
  auto constant = [](Inst* c, float& v) {
    if (c->op == Op::VSplat)
      c = c->args[0];
    if (c->op != Op::Const || c->ty != IT_F32)
      return false;
    v = (float)decodeFloat(IT_F32, c->imm);
    return true;
  };
  auto bound = [&](float& v) {
    for (u32 k = 0; k < 2; k++)
      if (constant(x->args[k], v)) {
        x = x->args[1 - k];
        return true;
      }
    return false;
  };
  float bias = 0, lo, hi;
  if (x->op == Op::FAdd && !bound(bias))
    return false;
  bool min = x->op == Op::FMin;
  if ((!min && x->op != Op::FMax) || !bound(min ? hi : lo) ||
      x->op != (min ? Op::FMax : Op::FMin) || !bound(min ? lo : hi))
    return false;
  return lo <= hi && lo + bias > -0x1p31f && hi + bias < 0x1p31f;
}

// (s < 0 ? s - 1 : s) is s + (s >> 31) in signed 32-bit lanes.
bool decrementNegative(Inst* x) {
  if (x->op != Op::Select)
    return false;
  Inst *c = x->args[0], *t = x->args[1], *s = x->args[2];
  if (c->op != Op::LtS || c->args[1]->op != Op::Const || c->args[1]->imm || s->op != Op::FToI ||
      t->op != Op::Add || t->args[0] != s || t->args[1]->op != Op::Const || t->args[1]->imm != -1)
    return false;
  Inst* a = c->args[0];
  return (a == s && c->imm == 32) || (a->op == Op::SExt && a->imm == 32 && a->args[0] == s);
}

// whether p is in a loop without h (if h is null: in any loop):
// code placed in p for h's loop would run in that loop. Natural loops of
// the back edges t -> d (d dominates t): d and what reaches t avoiding d
bool otherLoop(IRFunc* f, Block* p, Block* h, LoopHeaders* kept = nullptr) {
  LoopHeaders now(f, false);
  LoopHeaders& loops = kept ? *kept : now;
  if (!loops.holds())
    loops.compute();
  Block* d = loops.then(p);
  if (!loops.known(d) || !f->domIn[d->id])
    return false;
  // the headers d of such loops dominate p: p's dominator chain
  Vec<u8> in;
  for (;;) {
    for (Block* t : d->preds)
      if (loops.dominates(d, t)) {
        irLoopBody(f, d, t, in);
        if (in[p->id] && (!h || !in[h->id]))
          return true;
      }
    i32 id = f->domIdom[d->id];
    if (id < 0 || (u32)id == d->id)
      break;
    d = loops.at[(u32)id];
  }
  return false;
}

bool collectHeaderLoop(IRFunc* f, Block* h, Vec<u8>& in) {
  if (h->preds.n < 2 || h->id >= f->domOrder.n || f->domOrder[h->id] < 0)
    return false;
  Vec<Block*> latches;
  for (Block* p : h->preds)
    if (p->id < f->domOrder.n && f->domOrder[p->id] >= 0 && irDominates(f, h, p))
      latches.push(p);
  if (!latches.n)
    return false;
  irLoopBody(f, h, latches, in);
  return true;
}

// shared IR builder and lowering helpers for Vectorizer and EarlyExit
struct VecBase {
  IRModule& M;
  IRFunc* f;
  const VecUnit& U;
  Block *H = nullptr, *L = nullptr, *P = nullptr, *preB = nullptr;
  Inst *iv = nullptr, *inc = nullptr;
  u8 lane = IT_VOID;  // vector type of the loop
  u32 S = 0;          // lane bytes
  IdVec<u8> role;
  static constexpr u8 WORD = 6;  // role of the values an outer loop's steps have in words (OuterLoop)
  IdVec<Inst*> vmap, splats, divisors;
  Inst* signSplat = nullptr;
  Loc loc{};

  VecBase(IRModule& m, IRFunc* fn) : M(m), f(fn), U(m.vec) {}
  virtual ~VecBase() = default;

  static bool isC(Inst* x) { return x->op == Op::Const; }
  static bool constLike(Inst* x) { return x->op == Op::Const || x->op == Op::Slot || x->op == Op::Global; }
  static void edge(Block* a, Block* b) { irAddEdge(a, b); }
  u32 caps() const { return U.caps[lane - IT_V8]; }

  virtual bool inLoop(Inst* x) = 0;
  virtual Inst* vec(Inst* x) = 0;
  virtual bool isRemat(Inst*) const { return false; }
  virtual bool fitsVal(Inst* x, u32 bits, bool sign) { return fitsBits(x, bits, sign); }
  struct Range {
    i64 lo = 0, hi = 0;
    bool ok = false;
  };
  virtual Range range(Inst*, u32 = 6) { return Range(); }

  // whether word x is known to fit in b bits (signed or unsigned)
  RIVR_NOINLINE static bool fitsBits(Inst* x, u32 b, bool sign, u32 depth = 4) {
    if (b >= 64)
      return true;
    if (x->op == Op::Const)
      return sign ? x->imm >= -(1ll << (b - 1)) && x->imm < (1ll << (b - 1)) : x->imm >= 0 && (u64)x->imm < (1ull << b);
    if (x->op == Op::Load || x->op == Op::Arg) {
      u32 w = x->size * 8u;
      return w && (w < b ? (!x->sign || sign) : w == b && x->sign == sign);
    }
    if (x->op == Op::SExt || x->op == Op::ZExt) {
      u32 w = (u32)x->imm;
      return w < b ? (x->op == Op::ZExt || sign) : w == b && (x->op == Op::SExt) == sign;
    }
    // logic of operands that fit does; an And clears what one operand lacks
    if ((x->op == Op::And || x->op == Op::Or || x->op == Op::Xor) && depth) {
      bool l = fitsBits(x->args[0], b, sign, depth - 1), r = fitsBits(x->args[1], b, sign, depth - 1);
      return (l && r) || (x->op == Op::And && !sign && (l || r));
    }
    return false;
  }
  // a compare's operands as the lanes hold them: a 32-bit compare (imm 32)
  // of values that fit in 32 bits is the word compare
  RIVR_NOINLINE bool cmpFits(Inst* x) {
    if (x->args[0]->ty != IT_W || x->args[1]->ty != IT_W)
      return false;
    bool uns = x->op == Op::LtU || x->op == Op::LeU, eq = x->op == Op::Eq || x->op == Op::Ne;
    auto both = [&](u32 bits, bool sign) { return fitsVal(x->args[0], bits, sign) && fitsVal(x->args[1], bits, sign); };
    u32 bits = 8 * S;
    if (bits == 32 && M.wordBits == 32 && x->args[0]->ty == IT_W)
      return true;
    // a negative operand wraps above the constant in words and in lanes
    if (uns && isC(x->args[1]) && bits <= 32) {
      Range a = range(x->args[0]);
      i64 c = x->args[1]->imm;
      if (a.ok && a.lo < 0 && a.hi < 1ll << bits && c >= 0 && c < (1ll << bits) + a.lo)
        return true;
    }
    if (x->imm == 32 && !(both(32, true) || ((eq || uns) && both(32, false))))
      return false;
    if (eq)
      return both(bits, false) || both(bits, true);
    if (bits < M.wordBits && both(bits, uns))
      return true;
    return both(bits, !uns);
  }
  RIVR_NOINLINE void stripDisp(Inst*& a, i64& disp) {
    while (a->op == Op::Add && isC(a->args[1]) && inLoop(a)) {
      disp = (i64)((u64)disp + (u64)a->args[1]->imm);
      role[a->id] = 2;
      a = a->args[0];
    }
  }
  RIVR_NOINLINE Inst* put(Block* b, Inst* i) {
    if (b == preB)
      b->insts.insert(b->insts.n - 1, i);
    else
      b->insts.push(i);
    return i;
  }
  Inst* make(Block* b, Op op, u8 ty) { return put(b, f->newInst(op, ty, b, loc)); }
  Inst* make(Block* b, Op op, u8 ty, Inst* a) { return put(b, f->newInst(op, ty, b, loc, a)); }
  Inst* make(Block* b, Op op, u8 ty, Inst* a, Inst* c) { return put(b, f->newInst(op, ty, b, loc, a, c)); }
  Inst* make(Block* b, Op op, u8 ty, Inst* a, Inst* c, Inst* d) { return put(b, f->newInst(op, ty, b, loc, a, c, d)); }
  RIVR_NOINLINE Inst* mkW(Block* b, Op op) { return make(b, op, IT_W); }
  RIVR_NOINLINE Inst* mkW(Block* b, Op op, Inst* a) { return make(b, op, IT_W, a); }
  RIVR_NOINLINE Inst* mkW(Block* b, Op op, Inst* a, Inst* c) { return make(b, op, IT_W, a, c); }
  RIVR_NOINLINE Inst* mkV(Block* b, Op op) { return make(b, op, lane); }
  RIVR_NOINLINE Inst* mkV(Block* b, Op op, Inst* a) { return make(b, op, lane, a); }
  RIVR_NOINLINE Inst* mkV(Block* b, Op op, Inst* a, Inst* c) { return make(b, op, lane, a, c); }
  RIVR_NOINLINE Inst* k(Block* b, i64 v) {
    Inst* c = make(b, Op::Const, IT_W);
    c->imm = canonW(v, M.wordBits);
    return c;
  }
  RIVR_NOINLINE void br(Block* a, Block* t) {
    Inst* x = make(a, Op::Br, IT_VOID);
    x->tgt[0] = t;
    edge(a, t);
  }
  RIVR_NOINLINE void condbr(Block* a, Inst* c, Block* t, Block* e) {
    Inst* x = make(a, Op::CondBr, IT_VOID, c);
    x->tgt[0] = t;
    x->tgt[1] = e;
    edge(a, t);
    edge(a, e);
  }
  RIVR_NOINLINE Inst* scaled(Block* b, Inst* idx, u32 sz) { return sz == 1 ? idx : mkW(b, Op::Shl, idx, k(b, log2u(sz))); }
  RIVR_NOINLINE Inst* splatKAt(Block* b, Inst*& s, i64 v) {
    if (!s)
      s = mkV(b, Op::VSplat, k(b, v));
    return s;
  }
  RIVR_NOINLINE Inst* notMask(Block* b, Inst* m) { return m->op == Op::Not && m->bb == b ? m->args[0] : mkV(b, Op::Not, m); }
  // integer compare as a lane mask (Eq/Ne/LtS/LeS/LtU/LeU); unsigned without
  // VC_LTU flips the sign bits unless both operands fit below them
  RIVR_NOINLINE Inst* emitIntCmpMask(Block* b, Block* hoistB, Inst* x, bool hoistXor) {
    Inst *a = x->args[0], *c = x->args[1];
    if (x->op == Op::Eq || x->op == Op::Ne) {
      Inst* _h2 = vec(c);
      Inst* e = mkV(b, Op::Eq, vec(a), _h2);
      return x->op == Op::Ne ? mkV(b, Op::Not, e) : e;
    }
    u32 bits = 8 * S;
    u64 half = 1ull << (bits - 1);
    i64 smin = bits == 64 ? INT64_MIN : -(i64)half, smax = (i64)(half - 1);
    u64 umax = lowMask(bits);
    auto splatAdj = [&](Inst* orig, i64 v) RIVR_NOINLINE {
      if (isRemat(orig))
        return mkV(b, Op::VSplat, k(b, v));
      if (!splats[x->id])
        splats[x->id] = mkV(hoistB, Op::VSplat, k(hoistB, v));
      return splats[x->id];
    };
    bool asUns = x->op == Op::LtU || x->op == Op::LeU ||
                 ((x->op == Op::LtS || x->op == Op::LeS) && bits < M.wordBits && fitsVal(a, bits, false) &&
                  fitsVal(c, bits, false) && !(fitsVal(a, bits, true) && fitsVal(c, bits, true)));
    if (!asUns && x->op == Op::LeS) {
      if (a->op == Op::Const && a->imm > smin) {
        Inst* _h3 = vec(c);
        return mkV(b, Op::LtS, splatAdj(a, a->imm - 1), _h3);
      }
      if (c->op == Op::Const && c->imm < smax) {
        Inst* _h4 = splatAdj(c, c->imm + 1);
        return mkV(b, Op::LtS, vec(a), _h4);
      }
    }
    if (asUns) {
      bool le = x->op == Op::LeU || x->op == Op::LeS;
      if (caps() & VC_LTU) {
        if (le && a->op == Op::Const && (u64)a->imm > 0) {
          Inst* _h5 = vec(c);
          return mkV(b, Op::LtU, splatAdj(a, (i64)((u64)a->imm - 1)), _h5);
        }
        if (le && c->op == Op::Const && (u64)c->imm < umax) {
          Inst* _h6 = splatAdj(c, (i64)((u64)c->imm + 1));
          return mkV(b, Op::LtU, vec(a), _h6);
        }
        Inst *p = vec(a), *q = vec(c);
        Inst* m = le ? mkV(b, Op::LtU, q, p) : mkV(b, Op::LtU, p, q);
        return le ? mkV(b, Op::Not, m) : m;
      }
      // unsigned compare at the sign bit boundary: x <u half is x >=s 0, x >=u half is x <s 0
      if (c->op == Op::Const && (u64)c->imm == (le ? half - 1 : half)) {
        Inst* _h7 = vec(a);
        return mkV(b, Op::LtS, splatAdj(c, -1), _h7);
      }
      if (a->op == Op::Const && (u64)a->imm == (le ? half : half - 1)) {
        Inst* _h8 = splatAdj(a, 0);
        return mkV(b, Op::LtS, vec(c), _h8);
      }
      bool flip = !(fitsVal(a, bits - 1, false) && fitsVal(c, bits - 1, false));
      auto xored = [&](Inst* v) RIVR_NOINLINE {
        if (!flip)
          return v;
        return mkV(hoistXor && v->bb == hoistB ? hoistB : b, Op::Xor, v, splatKAt(hoistB, signSplat, (i64)half));
      };
      auto adjC = [&](Inst* orig, u64 v) RIVR_NOINLINE { return splatAdj(orig, (i64)(flip ? (v ^ half) : v)); };
      if (le && a->op == Op::Const && (u64)a->imm > 0) {
        Inst* _h0 = xored(vec(c));
        return mkV(b, Op::LtS, adjC(a, (u64)a->imm - 1), _h0);
      }
      if (le && c->op == Op::Const && (u64)c->imm < umax) {
        Inst* _h1 = adjC(c, (u64)c->imm + 1);
        return mkV(b, Op::LtS, xored(vec(a)), _h1);
      }
      Inst* p = a->op == Op::Const ? adjC(a, (u64)a->imm) : xored(vec(a));
      Inst* q = c->op == Op::Const ? adjC(c, (u64)c->imm) : xored(vec(c));
      Inst* m = le ? mkV(b, Op::LtS, q, p) : mkV(b, Op::LtS, p, q);
      return le ? mkV(b, Op::Not, m) : m;
    }
    bool le = x->op == Op::LeS;
    Inst *p = vec(a), *q = vec(c);
    Inst* m = le ? mkV(b, Op::LtS, q, p) : mkV(b, Op::LtS, p, q);
    return le ? mkV(b, Op::Not, m) : m;
  }
};

struct Vectorizer : VecBase {
  Block *E = nullptr, *X = nullptr;
  Vec<Inst*> headerHoist;  // invariant header ops deferred until transform()
  // the body: blocks from E to the latch L in reverse postorder, by block id
  // their index (~0u outside), on every path from E to L (no lane mask),
  // the first instruction of each in seq and of its edges in emask, the
  // body's instructions in order
  Vec<Block*> R;
  Vec<u32> ri, bstart, eoff;
  Vec<u8> every;
  Vec<Inst*> seq;
  bool masked = false;  // a block runs under a lane mask
  // by mem index: the last store of a location stored in conditional blocks
  // (~0u none), one store of the values the lanes' paths stored last
  Vec<u32> slast;
  // in the body being emitted: masks of the blocks and of their branches'
  // edges by successor (null: all lanes), the merged stores' values
  Vec<Inst*> bmask, emask, sval;
  IdVec<u32> chain;  // by id: the reduction of a chain node (role 5)
  Inst *step = nullptr, *n = nullptr, *i0 = nullptr, *cmp = nullptr;
  // the counter (and its step iv + 1, then also the counter) as lane values:
  // lane j of a vector of elements idx.. holds idx + j
  bool ivLane = false, stepLane = false, ivOut = false;
  u8 flane = IT_VOID;   // float loops: the lane type of their accesses
  bool f16Max = false;  // f16 max(x, k >= 0) lowered to signed i16 SMax lanes
  // float loops with integer accesses of the float lanes' width (VC_CVT):
  // integer values in integer lanes beside them, no masks
  bool mixed = false, ints = false;
  u32 regNeed = 0;
  u32 least = 0;        // integer lanes of at least these bytes
  bool noRegs = false;  // the integer lanes' vectors do not fit the registers
  bool deferStores = false;
  Vec<Inst*> deferredStores;
  // sz: element bytes; ix: an invariant index term, element base + ix + iv;
  // st: elements per step (strided addresses, which have no ix)
  struct Mem {
    Inst* op;
    Inst* base;
    i64 disp;
    u32 sz;
    Inst* ix;
    u32 st = 1;
    bool rev = false;   // base + (ix - iv) * sz + disp
    bool ineg = false;  // -ix
  };
  Vec<Mem> mem;  // loads and stores in body order
  // indices ext(sign * at), with at = base + offset +- iv
  struct Wrap {
    Inst* ext;
    Affine at;
    i32 sign;
  };
  Vec<Wrap> wraps;
  bool reverse = false;  // accesses that step down
  // only such, in no lane order that counts: a vector holds the block of its
  // steps in memory order, the last step first (loop reversal of the block;
  // Wolf and Lam, IEEE TPDS 1991)
  bool blocks = false;
  bool turned(const Mem& m) const { return m.rev && !blocks; }
  IdVec<Inst*> inG;       // by original id
  IdVec<Inst*> masks;     // by original id: the lane masks of compares
  Block* curB = nullptr;  // the body being emitted
  Inst *zeroSplat = nullptr, *oneSplat = nullptr;
  // reductions r = phi(init, root), root r op x1 op x2 ... on each path by
  // operations of one kind (op: Add, Sub, Xor, Or or And), phis and selects,
  // maybe extended (ext); acc their accumulator in the loops being emitted,
  // wide the word that flushed narrow lanes added up to; dep (~0u: none) a
  // dependent running sum b += a_next (pre false) or b += a (pre true)
  struct Red {
    Inst* phi;
    Inst* op;
    Inst* ext;
    Inst* root;
    Inst* acc;
    Inst* wide = nullptr;
    u32 dep = ~0u;
    bool pre = false;
    Op mm = Op::Const;  // FMin or FMax: root is mm(with, phi)
    Inst* with = nullptr;
    u8 accTy = 0;           // a sum of byte lanes in wider accumulator lanes (VAccW), 0: the lanes
    bool exactSum = false;  // narrow lanes summed exactly into wider word (VRed aux 1)
    bool prod = false;      // its terms are products of signed halfwords (prodTerm)
    bool perTerm = false;   // the terms of a step reach the accumulator one by one: their sum wraps in a lane
    bool minMax() const { return mm != Op::Const; }
  };
  Vec<Red> reds;
  u8 aty(const Red& r) const { return r.accTy ? r.accTy : lane; }
  // a branch that only chooses a minimum's or maximum's value: no masks
  bool mmBranch(Inst* t) { return t->op == Op::CondBr && role[t->args[0]->id] == 5; }
  bool isDepBase(u32 id) const {
    for (const Red& r : reds)
      if (r.dep == id)
        return true;
    return false;
  }
  RIVR_NOINLINE bool hasDep() const {
    for (const Red& r : reds)
      if (r.dep != ~0u)
        return true;
    return false;
  }
  // sums in lanes narrower than their result: the vector steps each
  // accumulator takes before its lanes are added to the word (0: no flushes)
  u32 flushAt = 0;
  // a VLen of all the lanes: AVL >= 2 * VLMAX gives VLMAX (RVV 1.0 6.3,
  // VLMAX <= 65536), SVE's at most 256 lanes
  static const i64 WHOLE = 1 << 17;
  u32 nchecks = 0, nsplats = 0;  // runtime overlap checks, invariants' splats
  u32 pb = 0;                    // the header's predecessor index of the latch
  Block* G = nullptr;            // the guard: checks and splats
  // the scaled index and the addresses of the body being emitted, one per
  // array and displacement
  Block* bodyB = nullptr;
  Inst *bodyIdx = nullptr, *bodyScaled[ELEM_SIZES] = {};  // by log2 element bytes
  Vec<Mem> bodyAddr;
  Vec<Mem> derived;  // the arrays with index terms (arr)
  // fixed width: lane values affine in the counter (aff 1, coefficient
  // coef), those that others use (aff 2) as induction variables: their
  // vector in the body being emitted and the splat they step by
  // (scalable: wholeAff, in loops of whole vectors only)
  IdVec<u8> aff, wholeAff;
  IdVec<i64> coef;
  struct Ind {
    Inst* x;
    Inst* cur;
    Inst* step;
  };
  Vec<Ind> inds;
  Inst *curIdx = nullptr, *curVl = nullptr;  // the body's index and lanes
  Inst* downIdx = nullptr;                   // their sum, for blocks
  // interleaved groups (Nuzman, Rosen and Zaks, "Auto-vectorization of
  // interleaved data for SIMD", PLDI 2006): accesses base + iv * st * sz +
  // start + pos * sz, a structure per lane; seg: the unit's structure loads
  // and stores, else the structure packed in each lane, its fields by shifts,
  // or (perm) blocks of structures permuted, their sources psrc[src ..], or
  // (zip) the vectors of whole fields interleaved; copy: a store of fields of
  // loads as they are, permuted from the loads' sources or, without perm, by
  // shifts of lanes of the structure's width (a load's copy: only for that)
  struct Group {
    static constexpr bool relocatable = true;
    Inst* base;
    i64 start;
    u32 sz, st, used;
    bool store, seg, sign;
    Inst *first, *last, *v;
    bool perm = false, zip = false, copy = false, dotb = false, dotBias = false, dotUns = false;
    u32 src = 0;
    u8 dotC[DOT_BYTES] = {};
    i64 dotOff = 0;
    Inst *dotRoot = nullptr, *dotVec = nullptr, *dotOffVec = nullptr;
    Inst* ctl = nullptr;  // perm: the VAlignCtl of windows of whole vectors
  };
  Vec<Group> groups;
  Vec<u32> grp;       // by mem index: its group, ~0u none
  IdVec<u8> dotDead;  // by id: consumed by a dotb group (1) or a fused VAccW (2)
  // by id: sums of 16-bit products (pairSums)
  enum : u8 { PAIR_IN = 1,
              PAIR_SUM,
              PAIR_LOW };
  IdVec<u8> pairs;
  Inst* dotSign = nullptr;                       // preheader splat of 0x80 for biased VDotB
  u32 tail = 0;                                  // elements past each vector a group's loads read
  Inst* fieldMask[ELEM_SIZES][ELEM_SIZES] = {};  // by log2 lane bytes, log2 field bytes
  Vec<Inst*> maskSplats;                         // copied and zipped groups' masks and constants in G
  Vec<Inst*> psrc;                               // permuted groups' source vectors in the body being emitted
  // permute controls: their bytes (perm each), vectors in G (null: not yet)
  Vec<u8> ctlBytes;
  Vec<Inst*> ctlInst;
  IdVec<u8> remat;  // by id: an invariant splat at each use, not before the loop
  // the copies of a step interleave by this factor (by the registers): accumulators each, inductions as cur + j * step
  u32 inter = 1;
  u64 cost = 0;       // the operations of a vector step
  u32 rolled = 1;     // the copies of a step of a loop re-rolled (comp/reroll.cc)
  u32 peel = ~0u;     // the access the scalar loop steps to an aligned address, ~0u none
  u32 nov = 0;        // the overlap checks, before the alignment checks
  bool unal = false;  // the vector loops of non-congruent arrays (alignOpt): unaligned accesses
  // realignment (units with realign): the loads of arrays not congruent to the
  // peeled one read the aligned vectors around each (Eichenberger, Wu and
  // O'Brien, PLDI 2004), a step's last that of the next (s.prev, carried)
  // unpacked streams (units with unpack) read whole vectors of narrower
  // elements (ty), parts lanes each, used where a step has whole vectors
  struct Stream {
    Mem m;
    Inst *ctl, *prev, *phi, *init, *at, *v;
    u8 ty;
    u32 parts;
    bool carry;
    bool live = true;
  };
  Vec<Stream> streams;
  u32 curCopies = 0;  // the vectors per step of the loop being emitted
  bool inVecLoop = false;
  Inst* repeatTail = nullptr;  // a full vector fits and its inputs are disjoint from the output
  Block* cleanup = nullptr;    // tail checks reached only when the unrolled loop leaves work
  bool noAliasPair = false;    // distinct bases in guarded vector loop are disjoint across unrolled copies
  bool halfPeelBaseInLoop = false;
  IdVec<u8> narrow;     // by id: the element bytes of a value computed before its lanes widen (narrowTrees), 0
  IdVec<Inst*> nvec;    // by id: its vector of this step, an invariant's splat of these elements
  IdVec<Inst*> nhalf;   // by id: the half of it that unpacked() is at
  Vec<Inst*> whole;     // by mem index: the unpacked load's whole vector of this step, a packed store's address
  Vec<Inst*> packed;    // by mem index * S + part: a packed store's values
  u32 nld = 0;          // the alignment checks of loads that may realign, from here on
  Vec<u32> ldChk;       // their accesses
  bool ral = false;     // the vector loops being emitted realign them
  bool ralAll = false;  // all loads realign, without a peel (VecUnit::ralSad)
  bool ralOk = false;   // registers for their streams
  u32 ralCtl = 0;       // of them the first ralCtl keep their control, the others compute it each step
  // realigned loads need no congruence (until registers for them lack); the
  // first ncarry streams carry their vector, the others load both each step
  bool ralFree = true;
  u32 ncarry = 0;

  LoopHeaders& loops;

  Vectorizer(IRModule& m, IRFunc* fn, LoopHeaders& loops) : VecBase(m, fn), loops(loops) {}

  RIVR_NOINLINE bool isHoisted(Inst* x) const {
    for (Inst* h : headerHoist)
      if (h == x)
        return true;
    return false;
  }
  bool inBody(Inst* x) { return x->bb->id < ri.n && ri[x->bb->id] != ~0u; }
  bool inLoop(Inst* x) override { return x->bb == H || inBody(x); }
  bool isRemat(Inst* x) const override { return x->id < remat.n && remat[x->id]; }
  RIVR_NOINLINE bool fitsVal(Inst* x, u32 bits, bool sign) override { return fits(range(x), bits, sign); }
  bool always(Block* b) { return every[ri[b->id]]; }
  bool invariant(Inst* x) { return !inLoop(x) || constLike(x) || isHoisted(x); }
  static bool dbg(Inst* x) { return x->op == Op::DbgValue; }
  // the vector type of x's lanes: the loop's, integers of mixed loops in
  // integer lanes of its width
  u8 vty(Inst* x) const { return mixed && !isFloatTy(x->ty) ? laneType(S) : lane; }
  u32 subBytes = 0;
  u32 vbytes() const { return subBytes ? subBytes : !mixed && isVecFloat(lane) && U.fpBytes ? (u32)U.fpBytes
                                                                                            : U.bytes; }
  static bool anyCmp(Op o) { return isCmp(o) || isFCmp(o); }
  // float lanes of a unit with dot products only (VC_DOT): float sums of
  // lane products or lanes, each vector's VDot added to a scalar
  bool dotOnly() const { return isVecFloat(lane) && (caps() & VC_DOT) && !(caps() & (VC_FADD | VC_FMUL)); }
  // a product that only sum reductions add
  RIVR_NOINLINE bool dotTerm(Inst* x) {
    for (Inst* u : x->users)
      if (!dbg(u) && (role[u->id] != 5 || u->op != Op::FAdd))
        return false;
    return true;
  }

  // --- recognition ---

  static bool invCb(Inst* x, void* ctx) { return static_cast<Vectorizer*>(ctx)->invariant(x); }
  // the index term of an address: (+/-iv + c + ix) << log2 sz, c constants
  // that add c * sz to disp
  RIVR_NOINLINE bool index(Inst* t, i32 sign, Mem& m) {
    Inst* s = nullptr;
    if (m.sz > 1) {
      if (t->op != Op::Shl || !inLoop(t) || t->args[1]->op != Op::Const || (u64)t->args[1]->imm >= 64 || (1ull << t->args[1]->imm) != m.sz)
        return false;
      s = t;
      t = t->args[0];
    }
    Affine af;
    // an extended sum: itself while it does not wrap (checks)
    Inst* e = (t->op == Op::SExt || t->op == Op::ZExt) && inLoop(t) && t->imm < M.wordBits ? t : nullptr;
    if (!decomposeUnitIndex(e ? e->args[0] : t, iv, sign, invCb, this, af, &role, 4) || !af.scale)
      return false;
    if (e) {
      bool seen = false;
      for (const Wrap& w : wraps)
        seen |= w.ext == e;
      if (!seen)
        wraps.push(Wrap{e, af, sign});
      role[e->id] = 2;
    }
    if (s)
      role[s->id] = 2;
    m.ix = af.base;
    m.ineg = af.neg;
    m.rev = af.scale < 0;
    m.disp = (i64)((u64)m.disp + (u64)af.offset * m.sz);
    return true;
  }
  // address = base + ((ix +/- iv) << log2 sz) + disp, with an invariant base
  RIVR_NOINLINE bool address(Inst* a, Mem& m) {
    stripDisp(a, m.disp);
    if ((a->op != Op::Add && a->op != Op::Sub) || !inLoop(a))
      return false;
    for (u32 k = a->op == Op::Sub; k < 2; k++) {
      Inst *t = a->args[k], *b = a->args[1 - k];
      // A row of a multidimensional array can add its offset before the index.
      bool row = !invariant(b) && b->op == Op::Add && b->args[1]->op == Op::Const && invariant(b->args[0]);
      if ((!row && !invariant(b)) || !index(t, a->op == Op::Sub ? -1 : 1, m))
        continue;
      if (row) {
        m.disp = (i64)((u64)m.disp + (u64)b->args[1]->imm);
        role[b->id] = 2;
        b = b->args[0];
      }
      role[a->id] = 2;
      m.base = b;
      return true;
    }
    return false;
  }
  static bool inLoopCb(Inst* x, void* ctx) { return static_cast<Vectorizer*>(ctx)->inLoop(x); }
  // address = base + iv * st * sz + disp, st from 1 to 8 elements
  RIVR_NOINLINE bool strided(Inst* a, u32 sz, Inst*& base, i64& disp, u32& st) {
    disp = 0;
    stripDisp(a, disp);
    if (a->op != Op::Add || !inLoop(a))
      return false;
    for (u32 k = 0; k < 2; k++) {
      Inst *t = a->args[k], *b = a->args[1 - k];
      Affine af;
      if (!invariant(b) || !decomposeStridedIndex(t, iv, inLoopCb, this, af, &role) ||
          (u64)af.scale % sz || (u64)af.scale / sz < 1 || (u64)af.scale / sz > 8)
        continue;
      role[a->id] = 2;
      base = b;
      disp = (i64)((u64)disp + (u64)af.offset);
      st = (u32)((u64)af.scale / sz);
      return true;
    }
    return false;
  }
  static bool sameBase(const Mem& a, const Mem& b) { return a.base == b.base && a.ix == b.ix && a.ineg == b.ineg; }
  static bool same(const Mem& a, const Mem& b) { return sameBase(a, b) && a.rev == b.rev; }

  // --- value ranges ---
  // lanes of L bits compute words modulo 2^L: sums, products, logic and
  // left shifts are exact there, right shifts need operands that fit in L
  // bits; the interval of word x as a signed value, ok false if unknown
  IdVec<Range> ranges;
  IdVec<u8> ranged;
  RIVR_NOINLINE Range range(Inst* x, u32 depth = 6) override {
    bool memo = inLoop(x) && x->id < ranged.n;
    if (memo && ranged[x->id]) {
      if (ranged[x->id] == 0xff)
        return Range();
      if (ranges[x->id].ok || ranged[x->id] > depth)
        return ranges[x->id];
    }
    if (memo)
      ranged[x->id] = 0xff;
    Range r = rangeOf(x, depth);
    if (memo) {
      ranged[x->id] = (u8)(depth + 1);
      ranges[x->id] = r;
    }
    return r;
  }
  RIVR_NOINLINE Range mkRange(i64 lo, i64 hi) const {
    u32 W = M.wordBits;
    i64 wmin = W >= 64 ? INT64_MIN : -(1ll << (W - 1)), wmax = W >= 64 ? INT64_MAX : (1ll << (W - 1)) - 1;
    Range r;
    r.lo = lo;
    r.hi = hi;
    r.ok = lo <= hi && lo >= wmin && hi <= wmax;
    return r;
  }
  RIVR_NOINLINE Range bitsRange(u32 b, bool sign) const {
    if (b >= M.wordBits || b >= 63)
      return Range();
    return sign ? mkRange(-(1ll << (b - 1)), (1ll << (b - 1)) - 1) : mkRange(0, (1ll << b) - 1);
  }
  RIVR_NOINLINE Range joinRange(const Range& a, const Range& b) const {
    return a.ok && b.ok ? mkRange(a.lo < b.lo ? a.lo : b.lo, a.hi > b.hi ? a.hi : b.hi) : Range();
  }
  RIVR_NOINLINE Range minMaxRange(Op op, const Range& a, const Range& b) const {
    if (op == Op::SMin)
      return a.ok && b.ok ? mkRange(a.lo < b.lo ? a.lo : b.lo, a.hi < b.hi ? a.hi : b.hi) : Range();
    if (op == Op::SMax)
      return a.ok && b.ok ? mkRange(a.lo > b.lo ? a.lo : b.lo, a.hi > b.hi ? a.hi : b.hi) : Range();
    if (op == Op::UMax)
      return a.ok && b.ok && a.lo >= 0 && b.lo >= 0 ? mkRange(a.lo > b.lo ? a.lo : b.lo, a.hi > b.hi ? a.hi : b.hi) : Range();
    if (a.ok && b.ok && a.lo >= 0 && b.lo >= 0)
      return mkRange(op == Op::And ? 0 : (a.lo < b.lo ? a.lo : b.lo), a.hi < b.hi ? a.hi : b.hi);
    if (a.ok && a.lo >= 0)
      return mkRange(0, a.hi);
    return b.ok && b.lo >= 0 ? mkRange(0, b.hi) : Range();
  }
  RIVR_NOINLINE Range arithRange(Op op, const Range& a, const Range& b) const {
    if (!a.ok || !b.ok)
      return Range();
    i64 v[4];
    bool of = false;
    if (op == Op::Mul) {
      of |= __builtin_mul_overflow(a.lo, b.lo, &v[0]) | __builtin_mul_overflow(a.lo, b.hi, &v[1]);
      of |= __builtin_mul_overflow(a.hi, b.lo, &v[2]) | __builtin_mul_overflow(a.hi, b.hi, &v[3]);
    } else if (op == Op::Add) {
      of |= __builtin_add_overflow(a.lo, b.lo, &v[0]) | __builtin_add_overflow(a.hi, b.hi, &v[1]);
      v[2] = v[0], v[3] = v[1];
    } else {
      of |= __builtin_sub_overflow(a.lo, b.hi, &v[0]) | __builtin_sub_overflow(a.hi, b.lo, &v[1]);
      v[2] = v[0], v[3] = v[1];
    }
    if (of)
      return Range();
    i64 lo = v[0], hi = v[0];
    for (i64 t : v) {
      lo = t < lo ? t : lo;
      hi = t > hi ? t : hi;
    }
    return mkRange(lo, hi);
  }
  RIVR_NOINLINE Range lerpRange(Inst* x, u32 depth) {
    Inst *p0 = x->args[0], *p1 = x->args[1];
    for (u32 s = 0; s < 2; s++) {
      Inst *ma = s ? p1 : p0, *mc = s ? p0 : p1;
      for (u32 j = 0; j < 2; j++) {
        Inst* sub = mc->args[j];
        i64 C = 0;
        Inst* a = nullptr;
        if (sub->op == Op::Sub && sub->args[0]->op == Op::Const && sub->args[0]->imm > 0) {
          C = sub->args[0]->imm;
          a = sub->args[1];
        } else if (sub->op == Op::Xor && sub->args[1]->op == Op::Const && sub->args[1]->imm > 0 &&
                   ((u64)sub->args[1]->imm & ((u64)sub->args[1]->imm + 1)) == 0) {
          C = sub->args[1]->imm;
          a = sub->args[0];
        } else {
          continue;
        }
        Inst* y = mc->args[1 - j];
        if (ma->args[0] != a && ma->args[1] != a)
          continue;
        Inst* xv = ma->args[ma->args[0] == a ? 1 : 0];
        Range ra = range(a, depth - 1), rx = range(xv, depth - 1), ry = range(y, depth - 1);
        if (!ra.ok || !rx.ok || !ry.ok || ra.lo < 0 || ra.hi > C)
          continue;
        auto eval = [&](i64 av, i64 x0, i64 y0, i64& out) {
          i64 t0, t1;
          return !__builtin_mul_overflow(av, x0, &t0) && !__builtin_mul_overflow(C - av, y0, &t1) &&
                 !__builtin_add_overflow(t0, t1, &out);
        };
        i64 l0, l1, h0, h1;
        if (eval(ra.lo, rx.lo, ry.lo, l0) && eval(ra.hi, rx.lo, ry.lo, l1) &&
            eval(ra.lo, rx.hi, ry.hi, h0) && eval(ra.hi, rx.hi, ry.hi, h1))
          return mkRange(l0 < l1 ? l0 : l1, h0 > h1 ? h0 : h1);
      }
    }
    return Range();
  }
  RIVR_NOINLINE Range initRange(u32 depth) {
    if (i0)
      return range(i0, depth);
    Range r;
    bool first = true;
    for (u32 k = 0; k < iv->args.n; k++) {
      if (k == pb)
        continue;
      Range a = range(iv->args[k], depth);
      r = first ? a : joinRange(r, a);
      first = false;
      if (!r.ok)
        return Range();
    }
    return r;
  }
  RIVR_NOINLINE bool upperBound(Inst* x, u32 depth, i64& hi) {
    Range r = range(x, depth);
    if (r.ok) {
      hi = r.hi;
      return true;
    }
    if (!depth)
      return false;
    if (x->op == Op::SMin) {
      for (u32 k = 0; k < 2; k++)
        if (x->args[k]->op == Op::Const) {
          hi = x->args[k]->imm;
          return true;
        }
    }
    if (x->op == Op::Select) {
      Inst *c = x->args[0], *t = x->args[1], *f = x->args[2];
      if ((c->op == Op::LtS || c->op == Op::LeS) && !c->imm) {
        if (c->args[0] == t && c->args[1] == f && f->op == Op::Const) {
          hi = f->imm;
          return true;
        }
      }
    }
    return false;
  }
  RIVR_NOINLINE Range rangeOf(Inst* x, u32 depth) {
    u32 W = M.wordBits;
    i64 wmin = W >= 64 ? INT64_MIN : -(1ll << (W - 1)), wmax = W >= 64 ? INT64_MAX : (1ll << (W - 1)) - 1;
    if (x->ty != IT_W || !depth)
      return Range();
    auto arg = [&](u32 k) { return range(x->args[k], depth - 1); };
    auto cnt = [&]() { Inst* c = x->args[1]; return c->op == Op::Const && c->imm >= 0 && c->imm < (i64)W ? (i32)c->imm : -1; };
    // the counter in the body steps by 1 from i0 while below n: i0 <= iv < n
    // (unsigned compares: below an n known to be nonnegative)
    if (x == iv) {
      Range a = initRange(depth - 1), b = range(n, depth - 1);
      if (cmp->imm || (b.ok && b.hi <= wmin))
        return Range();
      if (cmp->op == Op::LtS)
        return mkRange(a.ok ? a.lo : wmin, b.ok ? b.hi - 1 : wmax - 1);
      return b.ok && b.lo >= 0 ? mkRange(a.ok && a.lo >= 0 ? a.lo : 0, b.hi - 1) : Range();
    }
    switch (x->op) {
    case Op::Const: return mkRange(x->imm, x->imm);
    case Op::Bswap:
    case Op::BitRev:
    case Op::Clmul:
    case Op::ClmulH: return bitsRange((u32)x->imm, false);
    case Op::Clz:
    case Op::Ctz:
    case Op::Popcnt: return mkRange(0, x->imm ? x->imm : M.wordBits);
    case Op::Load:
    case Op::Arg: return x->size ? bitsRange(x->size * 8u, x->sign) : Range();
    case Op::ZExt:
    case Op::SExt: {
      Range a = arg(0), e = bitsRange((u32)x->imm, x->op == Op::SExt);
      return a.ok && e.ok && a.lo >= e.lo && a.hi <= e.hi ? a : e;
    }
    case Op::Add:
    case Op::Sub:
    case Op::Mul: {
      // n - iv inside a loop with i0 <= iv < n: 1 <= n - iv <= hi(n) - i0
      if (x->op == Op::Sub && x->args[0] == n && x->args[1] == iv && cmp->op == Op::LtS && !cmp->imm) {
        Range a = initRange(depth - 1);
        i64 hi = 0;
        if (a.ok && a.lo >= 0 && upperBound(n, depth - 1, hi) && hi > a.lo)
          return mkRange(1, hi - a.lo);
      }
      // a - ((a + t) & -2^k), a remainder's expansion: ((a + t) mod 2^k) - t
      Inst* m = x->args[1];
      if (x->op == Op::Sub && m->op == Op::And && m->args[1]->op == Op::Const) {
        u64 low = ~(u64)m->args[1]->imm & lowMask(W);
        Inst *a = x->args[0], *b = m->args[0];
        Range t = b == a ? mkRange(0, 0) : Range();
        if (b->op == Op::Add && (b->args[0] == a || b->args[1] == a))
          t = range(b->args[b->args[0] == a ? 1 : 0], depth - 1);
        if (!(low & (low + 1)) && low < (1ull << 62) && t.ok && t.lo >= 0)
          return mkRange(-t.hi, (i64)low - t.lo);
      }
      // a * x + (C - a) * y with 0 <= a <= C: linear in a, monotone in x and y
      if (x->op == Op::Add && x->args[0]->op == Op::Mul && x->args[1]->op == Op::Mul) {
        Range lr = lerpRange(x, depth);
        if (lr.ok)
          return lr;
      }
      Range rb = arg(1);
      return arithRange(x->op, arg(0), rb);
    }
    // remainders by constants: below the divisor's magnitude, signed by a's
    case Op::RemS:
    case Op::RemU: {
      Inst* d = x->args[1];
      if (d->op != Op::Const || !d->imm || d->imm == INT64_MIN || x->imm)
        return Range();
      i64 r = (d->imm < 0 ? -d->imm : d->imm) - 1;
      if (x->op == Op::RemU)
        return d->imm > 0 ? mkRange(0, r) : Range();
      Range a = arg(0);
      if (!a.ok)
        return mkRange(-r, r);
      i64 lo = a.lo < 0 ? a.lo : 0, hi = a.hi > 0 ? a.hi : 0;
      return mkRange(lo > -r ? lo : -r, hi < r ? hi : r);
    }
    case Op::Neg: {
      Range a = arg(0);
      return a.ok && a.lo > INT64_MIN ? mkRange(-a.hi, -a.lo) : Range();
    }
    case Op::Not: {
      Range a = arg(0);
      return a.ok ? mkRange(~a.hi, ~a.lo) : Range();
    }
    case Op::And:
    case Op::SMin:
    case Op::SMax:
    case Op::UMin:
    case Op::UMax: {
      Range rb = arg(1);
      return minMaxRange(x->op, arg(0), rb);
    }
    case Op::Or:
    case Op::Xor: {
      Range a = arg(0), b = arg(1);
      if (!a.ok || !b.ok || a.lo < 0 || b.lo < 0)
        return Range();
      u64 m = (u64)(a.hi > b.hi ? a.hi : b.hi), p = 1;
      while (p <= m)
        p <<= 1;
      return mkRange(0, (i64)(p - 1));
    }
    case Op::Shl: {
      Range a = arg(0);
      i32 c = cnt();
      if (!a.ok || c < 0 || c >= 62)
        return Range();
      i64 lo, hi;
      if (__builtin_mul_overflow(a.lo, 1ll << c, &lo) || __builtin_mul_overflow(a.hi, 1ll << c, &hi))
        return Range();
      return mkRange(lo, hi);
    }
    case Op::ShrL: {
      Range a = arg(0);
      i32 c = cnt();
      if (c < 0)
        return a.ok && a.lo >= 0 ? mkRange(0, a.hi) : Range();
      if (a.ok && a.lo >= 0)
        return mkRange(a.lo >> c, a.hi >> c);
      return c ? bitsRange(W - (u32)c, false) : Range();
    }
    case Op::ShrA: {
      Range a = arg(0);
      i32 c = cnt();
      if (c < 0)
        return a.ok ? mkRange(a.lo < 0 ? a.lo : 0, a.hi > 0 ? a.hi : 0) : Range();
      return a.ok ? mkRange(a.lo >> c, a.hi >> c) : c ? bitsRange(W - (u32)c, true)
                                                      : Range();
    }
    case Op::UAddSat: {
      u32 b = (u32)x->imm;
      if (b >= W || b >= 63)
        return Range();
      i64 m = (1ll << b) - 1;
      Range a = arg(0), c = arg(1);
      if (a.ok && c.ok && a.lo >= 0 && c.lo >= 0 && a.hi <= m && c.hi <= m) {
        i64 lo = a.lo + c.lo, hi = a.hi + c.hi;
        return mkRange(lo > m ? m : lo, hi > m ? m : hi);
      }
      return mkRange(0, m);
    }
    // the quotient of a value that fits by a positive constant
    case Op::DivU: {
      Range a = arg(0);
      if (!a.ok || a.lo < 0 || !isC(x->args[1]) || x->args[1]->imm <= 0)
        return Range();
      return mkRange(a.lo / x->args[1]->imm, a.hi / x->args[1]->imm);
    }
    case Op::Abs: {
      Range a = arg(0);
      if (!a.ok)
        return Range();
      if (a.lo >= 0)
        return a;
      if (a.lo <= wmin)
        return Range();
      if (a.hi <= 0)
        return mkRange(-a.hi, -a.lo);
      return mkRange(0, -a.lo > a.hi ? -a.lo : a.hi);
    }
    case Op::Select: {
      Range rc = arg(2);
      return joinRange(arg(1), rc);
    }
    // a join's phi: its operands' union (header phis are reductions)
    case Op::Phi: {
      if (x->bb == H)
        return Range();
      Range u = arg(0);
      for (u32 k = 1; k < x->args.n && u.ok; k++)
        u = joinRange(u, arg(k));
      return u;
    }
    default: return anyCmp(x->op) ? mkRange(0, 1) : Range();
    }
  }
  RIVR_NOINLINE static bool fits(const Range& r, u32 bits, bool sign) {
    if (bits >= 64)
      return true;
    if (!r.ok || !bits)
      return false;
    if (sign) {
      i64 lim = (i64)(1ull << (bits - 1));
      return r.lo >= -lim && r.hi < lim;
    }
    return r.lo >= 0 && (u64)r.hi < (1ull << bits);
  }
  // x as the lanes compute it: whole words, or a value that fits
  bool exact(Inst* x, bool sign) { return 8 * S >= M.wordBits || fits(range(x), 8 * S, sign); }

  // the low bits of x that its users read, stores and extensions
  RIVR_NOINLINE u32 readBits(Inst* x) {
    u32 b = 0;
    for (Inst* u : x->users)
      if (!dbg(u)) {
        u32 w = u->op == Op::Store && u->args[0] != x ? 8u * u->size : isExt(u) ? (u32)u->imm
                                                                                : M.wordBits;
        b = w > b ? w : b;
      }
    return b;
  }

  // The two adds are wider than the lanes. Only the inputs have to fit.
  RIVR_NOINLINE Inst* avgSum(Inst* x) {
    if (!U.avg || S > 2 || mixed || (x->op != Op::ShrL && x->op != Op::ShrA) || !isC(x->args[1]) || x->args[1]->imm != 1)
      return nullptr;
    Inst* a = x->args[0];
    if (a->op != Op::Add || !laneValue(a) || dotDead[a->id] || !isC(a->args[1]) || a->args[1]->imm != 1)
      return nullptr;
    Inst* s = a->args[0];
    return s->op == Op::Add && laneValue(s) && !dotDead[s->id] && exact(s->args[0], false) && exact(s->args[1], false) ? s : nullptr;
  }

  // a division or remainder by a constant in lanes: by shifts for powers of
  // two, else by the high half of a product (Granlund and Montgomery, PLDI
  // 1994, figures 4.2 and 5.2)
  struct LaneDiv {
    bool sign, rem, neg, add;  // add: the multiplier has bit 8 * S too
    u32 pre, sh;
    u64 d, m;  // m 0: d is a power of two
  };
  RIVR_NOINLINE bool divLanes(Inst* x, LaneDiv& v) {
    u32 bits = 8 * S, c = caps();
    if (x->ty != IT_W || !isC(x->args[1]) || S < 2)
      return false;
    v = {};
    v.sign = x->op == Op::DivS || x->op == Op::RemS;
    v.rem = x->op == Op::RemS || x->op == Op::RemU;
    if (!exact(x->args[0], v.sign) && !(x->imm == 32 && bits == 32))
      return false;
    i64 d = x->args[1]->imm;
    u32 w = x->imm ? (u32)x->imm : M.wordBits;
    d = v.sign ? canonW(d, w) : (i64)((u64)d & lowMask(w));
    v.neg = v.sign && d < 0;
    v.d = v.neg ? 0 - (u64)d : (u64)d;
    if (v.d < 2 || v.d > lowMask(bits - v.sign))
      return false;
    bool pow2 = !(v.d & (v.d - 1));
    u32 need = VC_SHRL | (v.sign ? (u32)(VC_SHRA | VC_ADD | VC_LOGIC) : 0u) | (v.rem ? VC_ADD | (pow2 ? VC_SHL : VC_MUL) : 0u);
    if (pow2) {
      v.sh = ceilLog2(v.d);
      return (c & need) == need;
    }
    if (!(U.mulhi & S))
      return false;
    u32 p = bits - v.sign;
    Range r = range(x->args[0]);
    if (!v.sign && r.ok && r.lo >= 0 && r.hi && (u64)r.hi <= lowMask(bits))
      p = 64 - (u32)__builtin_clzll((u64)r.hi);
    // (an unsigned quotient of 0 or 1 is a compare)
    if (ceilLog2(v.d) >= p + v.sign)
      return false;
    Wide m = chooseMultiplier(v.d, bits, p, v.sh);
    if (m.top && !(v.d & 1)) {
      v.pre = (u32)__builtin_ctzll(v.d);
      m = chooseMultiplier(v.d >> v.pre, bits, p - v.pre, v.sh);
    }
    v.add = m.top;
    v.m = m.lo;
    need |= v.add ? VC_ADD : 0u;
    return (c & need) == need;
  }
  RIVR_NOINLINE Inst* divInst(Block* b, Inst* x, const LaneDiv& v) {
    u8 t = vty(x);
    u32 bits = 8 * S;
    Inst *n = vec(x->args[0]), *q = n;
    auto op = [&](Op o, Inst* l, Inst* r) { return make(b, o, t, l, r); };
    auto shift = [&](Op o, Inst* l, u32 s) { return s ? op(o, l, k(b, s)) : l; };
    Inst* neg = v.sign ? shift(Op::ShrA, n, bits - 1) : nullptr;
    if (!v.m) {
      q = v.sign ? shift(Op::ShrA, op(Op::Add, n, shift(Op::ShrL, neg, bits - v.sh)), v.sh) : shift(Op::ShrL, n, v.sh);
    } else {
      Inst* m = splatK(splats[x->id], canonW((i64)v.m, bits));
      q = op(Op::MulHU, shift(Op::ShrL, n, v.pre), m);
      if (v.sign)
        q = op(Op::Sub, shift(Op::ShrA, op(Op::Sub, q, op(Op::And, neg, m)), v.sh), neg);
      else if (v.add) {
        Inst* _h0 = k(b, 1);
        q = shift(Op::ShrL, op(Op::Add, q, op(Op::ShrL, op(Op::Sub, n, q), _h0)), v.sh - 1);
      } else
        q = shift(Op::ShrL, q, v.sh);
    }
    if (v.rem)
      return op(Op::Sub, n, v.m ? op(Op::Mul, q, splatK(divisors[x->id], (i64)v.d)) : shift(Op::Shl, q, v.sh));
    return v.neg ? make(b, Op::Neg, t, q) : q;
  }
  // a shift down of a double-width product whose factors fit the lanes, from
  // the product's halves; round: with half of the last place added
  struct LaneMulHigh {
    Inst *a, *b;
    bool sign, arith, round;  // arith: bits above the product are its sign
    u32 sh;
  };
  RIVR_NOINLINE bool mulHigh(Inst* x, LaneMulHigh& h) {
    const u32 bits = 8 * S;
    if (mixed || isVecFloat(lane) || (x->op != Op::ShrL && x->op != Op::ShrA) || x->ty != IT_W || !isC(x->args[1]) || !((U.mulhi | U.mulhs) & S))
      return false;
    h.sh = (u32)x->args[1]->imm;
    if ((u64)x->args[1]->imm >= 2 * bits || h.sh < 2)
      return false;
    Inst* p = x->args[0];
    u32 w = M.wordBits;
    h.arith = x->op == Op::ShrA;
    if (isExt(p) && p->imm < w) {
      w = (u32)p->imm;
      h.arith = p->op == Op::SExt;
      p = p->args[0];
    }
    if (w < 2 * bits)
      return false;
    h.round = p->op == Op::Add && isC(p->args[1]) && p->args[1]->imm == (i64)1 << (h.sh - 1);
    if (h.round) {
      if (!laneValue(p))
        return false;
      p = p->args[0];
    }
    if (p->op != Op::Mul || !laneValue(p) || (dotDead.n && dotDead[p->id]))
      return false;
    h.a = p->args[0];
    h.b = p->args[1];
    Range ra = range(h.a), rb = range(h.b);
    h.sign = !(fits(ra, bits, false) && fits(rb, bits, false));
    if (!((h.sign ? U.mulhs : U.mulhi) & S) || (h.sign && (!fits(ra, bits, true) || !fits(rb, bits, true))))
      return false;
    if (w > 2 * bits)
      h.arith = h.sign;
    // the bits below the high half take the low half too
    if (U.mulLong && S == 2 && (h.sh < bits || (h.round && h.sh == bits)) && !mulRound(h))
      return false;
    // the sum stays below the product's width, its high half in the lanes
    if (h.round && ((!h.sign && w == 2 * bits) || (h.sh > bits && (!h.sign || h.sh == 2 * bits - 1))))
      return false;
    const u32 need = h.sh == bits && !h.round ? 0 : (h.sh < bits ? VC_SHL : 0u) | (h.sh > bits && h.arith ? VC_SHRA : VC_SHRL) | (h.round ? (u32)(VC_ADD | VC_SHRL) : 0u) | (h.sh < bits ? (u32)(VC_MUL | VC_LOGIC) : 0u) | (h.sh == bits ? (u32)VC_MUL : 0u);
    return (caps() & need) == need;
  }
  // the unit's rounded product of 15 fraction bits; where it saturates, factors
  // that are not both -1
  bool mulRound(const LaneMulHigh& h) {
    return h.round && h.sign && S == 2 && h.sh == 15 && U.mulhrs &&
           (U.mulhrs == VecUnit::WRAPS || range(h.a).lo > -0x8000 || range(h.b).lo > -0x8000);
  }
  RIVR_NOINLINE Inst* mulHighInst(Block* b, Inst* x, const LaneMulHigh& h) {
    const u32 bits = 8 * S;
    const u8 t = vty(x);
    Inst *p = vec(h.a), *q = vec(h.b);
    auto op = [&](Op o, Inst* l, Inst* r) { return make(b, o, t, l, r); };
    auto shift = [&](Op o, Inst* l, u32 s) { return s ? op(o, l, k(b, s)) : l; };
    if (mulRound(h))
      return op(Op::MulHRS, p, q);
    Inst* hi = op(h.sign ? Op::MulHS : Op::MulHU, p, q);
    auto splat1 = [&](i64 v) { return splatK(splats[x->id], v); };
    if (h.sh > bits) {
      if (h.round)
        hi = op(Op::Add, hi, splat1((i64)1 << (h.sh - bits - 1)));
      return shift(h.arith ? Op::ShrA : Op::ShrL, hi, h.sh - bits);
    }
    if (h.sh == bits && !h.round)
      return hi;
    // the bits of the low half below them
    Inst* lo = op(Op::Mul, p, q);
    lo = h.round ? shift(Op::ShrL, op(Op::Add, shift(Op::ShrL, lo, h.sh - 1), splat1(1)), 1) : shift(Op::ShrL, lo, h.sh);
    return op(h.round ? Op::Add : Op::Or, shift(Op::Shl, hi, bits - h.sh), lo);
  }

  // |a - b| of unsigned values that fit the lanes, though the difference does
  // not: Abs of the difference (sign extended), or a select of a - b where
  // b < a (b <= a) and of b - a otherwise, differences zero extended to the lanes
  RIVR_NOINLINE bool absDiff(Inst* x, Inst*& a, Inst*& b) {
    u32 bits = 8 * S;
    auto diff = [&](Inst* d, bool sel, Inst*& p, Inst*& q) {
      while ((d->op == Op::SExt && d->imm > bits) || (sel && d->op == Op::ZExt && d->imm >= bits))
        d = d->args[0];
      if (d->op != Op::Sub)
        return false;
      p = d->args[0];
      q = d->args[1];
      return laneValue(p) && laneValue(q) && fits(range(p), bits, false) && fits(range(q), bits, false);
    };
    // the word holds the signed difference; a signed compare orders as unsigned
    if (mixed || x->ty != IT_W || bits >= M.wordBits)
      return false;
    if (x->op == Op::Abs)
      return diff(x->args[0], false, a, b);
    Inst *c = x->args[0], *p, *q;
    if (x->op != Op::Select || !diff(x->args[1], true, a, b) || !diff(x->args[2], true, p, q) || p != b || q != a)
      return false;
    return (c->op == Op::LtU || c->op == Op::LtS || c->op == Op::LeU || c->op == Op::LeS) && c->args[0] == b && c->args[1] == a;
  }
  // its lanes: UAbd, or the maximum less the minimum
  bool absDiffOp(Inst* x) {
    Inst *a, *b;
    return (U.abd & S) || (U.caps[vty(x) - IT_V8] & (VC_UMIN | VC_ADD)) == (VC_UMIN | VC_ADD) ? absDiff(x, a, b) : false;
  }
  // x is made of the lanes it is the difference of: not an Abs of a difference that fits them
  bool diffOfOperands(Inst* x) { return absDiffOp(x) && (x->op != Op::Abs || (U.abd & S) || !exact(x->args[0], true)); }
  RIVR_NOINLINE Inst* absDiffInst(Block* b, Inst* x) {
    Inst *p, *q;
    absDiff(x, p, q);
    u8 t = vty(x);
    Inst *va = vec(p), *vb = vec(q);
    if (U.abd & S)
      return make(b, Op::UAbd, t, va, vb);
    Inst* _h0 = make(b, Op::UMin, t, va, vb);
    return make(b, Op::Sub, t, make(b, Op::UMax, t, va, vb), _h0);
  }

  // a shift down by a constant below the lane width whose operand's lanes hold its bits
  bool plainShift(Inst* x) {
    const bool sign = x->op == Op::ShrA;
    return isC(x->args[1]) && (u64)x->args[1]->imm < 8 * S && (U.caps[vty(x) - IT_V8] & (sign ? VC_SHRA : VC_SHRL)) &&
           (exact(x->args[0], sign) || readBits(x) + (u32)x->args[1]->imm < 8 * S);
  }
  // a shift down that takes the halves of its product
  bool highShift(Inst* x, LaneMulHigh& h) {
    return (x->op == Op::ShrL || x->op == Op::ShrA) && isC(x->args[1]) && !plainShift(x) && !avgSum(x) && mulHigh(x, h);
  }
  // a shift by an invariant count that is not constant
  bool shiftBy(Inst* x) { return U.shiftBy && x->op >= Op::Shl && x->op <= Op::ShrA && x->args[1]->op != Op::Const && !laneValue(x->args[1]); }
  // the count of shift x is below the lane width
  bool countFits(Inst* x) { return (x->noOvf && 8 * S >= 32) || fits(range(x->args[1]), log2u(8 * S), false); }
  // a shift of each lane by its own count
  bool shiftVar(Inst* x) {
    return x->op >= Op::Shl && x->op <= Op::ShrA && (U.shiftVar[x->op == Op::ShrA] & S) && laneValue(x->args[1]) && countFits(x);
  }
  // the count of x stays a word
  bool wordCount(Inst* x) {
    return (x->op >= Op::Shl && x->op <= Op::ShrA && x->args[1]->op == Op::Const) || x->op == Op::RotL || x->op == Op::RotR;
  }
  // the minimum or maximum x of lanes, where the values' order does not depend
  // on the sign the cheaper one, unsigned among equals (saturating narrowing)
  RIVR_NOINLINE Op extreme(Inst* x) {
    bool mn = x->op == Op::SMin || x->op == Op::UMin;
    Op s = mn ? Op::SMin : Op::SMax, u = mn ? Op::UMin : Op::UMax;
    if (!fits(range(x->args[0]), 8 * S - 1, false) || !fits(range(x->args[1]), 8 * S - 1, false))
      return x->op;
    u32 cs = vecOp(M, s, vty(x)), cu = vecOp(M, u, vty(x));
    return cu && (!cs || cu <= cs) ? u : s;
  }
  // a lane operation the unit has or expand() lowers (vecOp) that
  // computes the scalar code's bits in lanes of S bytes
  RIVR_NOINLINE bool laneOp(Inst* x) {
    u8 lt = vty(x);
    bool fl = isVecFloat(lt), ft = fl && x->ty == laneTy(lane);
    u32 bits = 8 * S, c = U.caps[lt - IT_V8], fc = caps();
    bool cnt = x->args.n > 1 && x->args[1]->op == Op::Const && (u64)x->args[1]->imm < bits, by = (shiftBy(x) && operand(x->args[1])) || shiftVar(x);
    switch (x->op) {
    case Op::Add:
    case Op::Sub:
    case Op::Neg: return !fl && x->ty == IT_W && (c & VC_ADD);
    case Op::UAddSat:
      if (fl || x->ty != IT_W)
        return false;
      if (x->imm == bits)
        return (c & VC_USAT) != 0;
      return x->imm < bits && (c & VC_ADD) && ((c & VC_UMIN) || vecOp(M, Op::SMin, lt)) && fits(range(x->args[0]), (u32)x->imm, false) && fits(range(x->args[1]), (u32)x->imm, false);
    case Op::Abs:
      return !fl && x->ty == IT_W && (absDiffOp(x) || (exact(x->args[0], true) && vecOp(M, x->op, lt)));
    case Op::SMin:
    case Op::SMax:
    case Op::UMin:
    case Op::UMax: {
      bool sg = x->op == Op::SMin || x->op == Op::SMax;
      return !fl && x->ty == IT_W && exact(x->args[0], sg) && exact(x->args[1], sg) && vecOp(M, extreme(x), lt);
    }
    case Op::Mul: return !fl && x->ty == IT_W && (c & (mulShift(x) >= 0 ? VC_SHL : VC_MUL));
    case Op::DivS:
    case Op::DivU:
    case Op::RemS:
    case Op::RemU: {
      LaneDiv v;
      return !fl && divLanes(x, v);
    }
    case Op::And:
    case Op::Or:
    case Op::Xor:
    case Op::Not: return !fl && x->ty == IT_W && (c & VC_LOGIC);
    // counts below the lane width, as the scalar code defines them (checks tests one not constant)
    case Op::Shl: return !fl && x->ty == IT_W && (cnt || by) && (c & VC_SHL);
    case Op::ShrL:
    case Op::ShrA: {
      bool sign = x->op == Op::ShrA;
      if (by)
        return !fl && x->ty == IT_W && (c & (sign ? VC_SHRA : VC_SHRL)) && exact(x->args[0], sign);
      LaneMulHigh h;
      return !fl && x->ty == IT_W && ((cnt && (avgSum(x) || plainShift(x))) || mulHigh(x, h));
    }
    case Op::Bswap: return !fl && x->ty == IT_W && x->imm <= bits && swapFits(x, lt, S);
    case Op::BitRev: return !fl && U.bitops && x->ty == IT_W && (u32)x->imm == bits;
    case Op::Clz:
    case Op::Ctz:
    case Op::Popcnt: return !fl && U.bitops && x->ty == IT_W && (x->imm ? (u32)x->imm : M.wordBits) == bits;
    case Op::Clmul:
    case Op::ClmulH: return !fl && (U.clmul & S) && x->ty == IT_W && (u32)x->imm == bits;
    case Op::RotL:
    case Op::RotR:
      return !fl && x->ty == IT_W && x->imm == bits && x->args[1]->op == Op::Const && vecOp(M, x->op, lt);
    // extensions at least to the lane width, or of values that fit, are the
    // lanes themselves; narrower ones a mask or two shifts
    case Op::SExt:
    case Op::ZExt:
      if (fl)
        return false;
      if (x->imm >= bits || extIsLane(x))
        return true;
      return x->op == Op::ZExt ? (c & VC_LOGIC) != 0 : (c & (VC_SHL | VC_SHRA)) == (VC_SHL | VC_SHRA);
    // compares as lane masks (VC_CMP equality, VC_LT signed less than; the
    // others through not, swapped operands and the sign bit flipped)
    case Op::Eq:
    case Op::Ne:
      return !fl && !mixed && cmpFits(x) && (c & VC_CMP) && (c & VC_LOGIC) && (c & VC_ADD);
    case Op::LtS:
      if (mixed && bits == 32 && (fc & VC_FTOI) && (c & VC_SHRA)) {
        bool used = false;
        for (Inst* u : x->users) {
          if (dbg(u))
            continue;
          if (!decrementNegative(u) || !laneValue(u->args[2]))
            return false;
          used = true;
        }
        return used;
      }
      [[fallthrough]];
    case Op::LeS:
    case Op::LtU:
    case Op::LeU:
      return !fl && !mixed && cmpFits(x) && (c & VC_LT) && (c & VC_LOGIC) && (c & VC_ADD);
    // float compares as masks of the float lanes, for branches or, beside
    // integer lanes (mixed), their selects only
    case Op::FEq:
    case Op::FNe:
    case Op::FLt:
    case Op::FLe:
      if (f16Max)
        return x->args[0]->ty == IT_F16 && x->args[1]->ty == IT_F16 && branchesOnly(x);
      if (mixed)
        return U.bytes && x->args[0]->ty == laneTy(lane) && (fc & (x->op == Op::FEq || x->op == Op::FNe ? VC_CMP : VC_LT)) &&
               (x->op != Op::FNe || (fc & VC_LOGIC)) && choosesOnly(x);
      return fl &&
             (x->args[0]->ty == laneTy(lane) || (x->args[0]->ty == halfTy() && (c & VC_HALF))) &&
             (c & VC_LOGIC) && (c & (x->op == Op::FEq || x->op == Op::FNe ? VC_CMP : VC_LT)) && branchesOnly(x);
    // selects by their condition's mask, phis of joins by their edges'
    case Op::Select: return !fl && x->ty == IT_W && cond(x->args[0]) &&
                            (!mixed || (isFCmp(x->args[0]->op) && (c & VC_LOGIC)) || (bits == 32 && (fc & VC_FTOI) && (c & VC_ADD) && decrementNegative(x)));
    case Op::Phi: return (!mixed || U.bytes) && (f16Max ? x->ty == IT_F16 : fl ? ft || (x->ty == halfTy() && (c & VC_HALF))
                                                                               : x->ty == IT_W) &&
                         (c & VC_LOGIC);
    case Op::FAdd:
    case Op::FSub:
    case Op::FNeg:
    case Op::FAbs: return ft && (c & VC_FADD);
    case Op::FMul: return ft && ((c & VC_FMUL) || (dotOnly() && dotTerm(x)));
    // refined estimates only with -ffast-math, exact square root with VC_FSQRT
    case Op::FDiv: return ft && ((c & VC_FDIV) || (M.fast && (c & VC_FAPPROX)));
    case Op::FSqrt: return ft && ((c & VC_FSQRT) || (M.fast && (c & VC_FAPPROX)));
    case Op::FMin: return ft && (c & VC_FMIN) && M.minMax;
    case Op::FRound: return ft && (lane == IT_VF32 || lane == IT_VF64) && (U.fround[lane == IT_VF64] >> x->imm & 1);
    case Op::FMax: return f16Max ? (x->ty == IT_F16 && (c & VC_SMIN) && M.minMax) : (ft && (c & VC_FMIN) && M.minMax);
    // Signed conversions between lanes of equal width.
    case Op::IToF: {
      Inst* a = x->args[0];
      u32 w = U.cvtBits ? U.cvtBits : bits;
      return ft && mixed && (c & VC_CVT) && x->args.n == 1 && a->ty == IT_W && laneValue(a) &&
             ((x->sign && w == bits && M.wordBits == bits) || fits(range(a), w, true));
    }
    case Op::FToI:
      return mixed && x->ty == IT_W && x->sign && !x->imm && x->args[0]->ty == laneTy(lane) &&
             (M.wordBits == bits ? (fc & (VC_CVT | VC_FTOI)) : (fc & VC_FTOI) && (x->size == 4 || fitsI32(x->args[0])));
    // f16 to and from f32 lanes, f32 to and from f64 lanes: the accesses convert
    case Op::FConv:
      return (c & VC_HALF) && ((x->ty == laneTy(lane) && x->args[0]->ty == halfTy()) ||
                               (x->ty == halfTy() && x->args[0]->ty == laneTy(lane) && halfStoreOnly(x)));
    default: return false;
    }
  }
  // Bswap x in lanes of type t (w bytes): the unit's, its byte permutes, or
  // of halves by shifts
  RIVR_NOINLINE bool swapFits(Inst* x, u8 t, u32 w) {
    u32 c = U.caps[t - IT_V8], need = VC_SHL | VC_SHRL | VC_LOGIC;
    return (U.bswap && (x->imm == 8 * w || (c & VC_SHRL))) || U.perm ||
           (x->imm == 16 && (c & need) == need && fits(range(x->args[0]), 16, false)) ||
           (x->imm == 16 && w == 2 && (c & need) == need);
  }
  // its control: the low imm bits of each w-byte lane reversed, zero above
  RIVR_NOINLINE void swapCtl(u32 imm, u32 w, Vec<u8>& c) {
    u32 n = imm / 8;
    c.clear();
    for (u32 k = 0; k < U.perm; k++) {
      u32 j = k % w, sig = M.bigEndian ? w - 1 - j : j, from = n - 1 - sig;
      c.push((u8)(sig < n ? k - j + (M.bigEndian ? w - 1 - from : from) : 0x80 + U.perm));
    }
  }
  RIVR_NOINLINE Inst* swap(Block* b, Inst* x, Inst* a, u8 t, u32 w) {
    u32 imm = (u32)x->imm, bits = 8 * w;
    if (U.bswap) {
      a = make(b, Op::Bswap, t, a);
      a->imm = bits;
      return imm < bits ? make(b, Op::ShrL, t, a, k(b, bits - imm)) : a;
    }
    if (U.perm) {
      Vec<u8> c;
      swapCtl(imm, w, c);
      return make(b, Op::VPerm, t, a, ctl(c));
    }
    Inst* _h0 = make(b, Op::ShrL, t, a, k(b, 8));
    Inst* s = make(b, Op::Or, t, make(b, Op::Shl, t, a, k(b, 8)), _h0);
    return imm < bits ? make(b, Op::And, t, s, splatK(splats[x->id], 0xffff)) : s;
  }
  // values computed in vectors of the narrow elements w bytes wide that they
  // are loaded from, one for S / w steps, and widened then (VUnpack): trees
  // of logic with a byte swap over zero extending loads and invariants
  RIVR_NOINLINE void narrowTrees() {
    narrow.assign(f->nextId, 0);
    if ((!U.unpack && !U.widen) || !U.bytes || isVecFloat(lane))
      return;
    for (Inst* x : seq) {
      if (role[x->id] != 1 || x->dead || aff[x->id])
        continue;
      auto width = [&](Inst* y) {
        u32 j = y->op == Op::Load && inLoop(y) && !y->sign ? memIdx(y) : ~0u;
        return j != ~0u && wholeLoad(j) ? mem[j].sz : y->id < narrow.n ? narrow[y->id]
                                                                       : 0u;
      };
      u32 w = width(x->args[0]);
      if (x->op == Op::Bswap) {
        if (w && x->imm == 8 * w && swapFits(x, laneType(w), w))
          narrow[x->id] = (u8)w;
      } else if (x->op == Op::And || x->op == Op::Or || x->op == Op::Xor) {
        Inst *p = x->args[0], *q = x->args[1];
        if (!w || !narrow[p->id]) {
          std::swap(p, q);
          w = width(p);
        }
        if (w && narrow[p->id] && (U.caps[laneType(w) - IT_V8] & VC_LOGIC) &&
            (width(q) == w || (!laneValue(q) && (x->op == Op::And || fits(range(q), 8 * w, false)))))
          narrow[x->id] = (u8)w;
      }
    }
  }
  // tree value x for the vector at off
  RIVR_NOINLINE Inst* narrowed(Block* b, Inst* x, i64 off) {
    u32 w = narrow[x->id], part = (u32)(off / (vbytes() / S)) % (S / w);
    u8 t = laneType(w);
    if (!part) {
      auto arg = [&](Inst* y) {
        if (y->op == Op::Load && laneValue(y))
          return whole[memIdx(y)];
        if (laneValue(y))
          return nvec[y->id];
        if (!nvec[y->id])
          nvec[y->id] = make(G, Op::VSplat, t, use(y, G));
        return nvec[y->id]->ty == t ? nvec[y->id] : make(G, Op::VSplat, t, use(y, G));
      };
      Inst* a = arg(x->args[0]);
      nvec[x->id] = x->op == Op::Bswap ? swap(b, x, a, t, w) : make(b, x->op, t, a, arg(x->args[1]));
    }
    return unpacked(b, x, nvec[x->id], vty(x), w, part, false);
  }
  // part of v's elements of w bytes in the lanes of t, x's value; units with
  // widen go by a half of v, kept for the next part
  RIVR_NOINLINE Inst* unpacked(Block* b, Inst* x, Inst* v, u8 t, u32 w, u32 part, bool sign) {
    auto step = [&](Inst* a, u8 to, u32 j) {
      Inst* u = make(b, Op::VUnpack, to, a);
      u->imm = j;
      u->size = (u8)w;
      u->sign = sign;
      return u;
    };
    if (U.widen && laneBytes(t) == 4 * w) {
      if (!(part & 1))
        nhalf[x->id] = step(v, laneType(2 * w), part / 2);
      v = nhalf[x->id];
      part &= 1;
      w *= 2;
    }
    return step(v, t, part);
  }
  // the half-width float type whose elements the lanes take converted (VC_HALF)
  u8 halfTy() const {
    if (lane == IT_VF64)
      return IT_F32;
    return lane == IT_VF32 ? (u8)IT_F16 : (u8)IT_VOID;
  }
  RIVR_NOINLINE static bool halfStoreOnly(Inst* x) {
    for (Inst* u : x->users)
      if (!dbg(u) && !(u->op == Op::Store && u->size == floatBits(x->ty) / 8 && u->args[1] == x && u->args[0] != x))
        return false;
    return true;
  }
  // a float compare that only branches use (no 0 or 1 in float lanes)
  RIVR_NOINLINE static bool branchesOnly(Inst* x) {
    for (Inst* u : x->users)
      if (!dbg(u) && u->op != Op::CondBr)
        return false;
    return true;
  }
  RIVR_NOINLINE static bool choosesOnly(Inst* x) {
    for (Inst* u : x->users)
      if (!dbg(u) && u->op != Op::CondBr && (u->op != Op::Select || u->ty != IT_W || u->args[1] == x || u->args[2] == x))
        return false;
    return true;
  }
  // a select's or branch's condition as a lane mask: a compare's, or the
  // nonzero lanes of a value that fits them
  RIVR_NOINLINE bool cond(Inst* x) {
    u32 c = caps(), bits = 8 * S;
    bool mask = anyCmp(x->op) && laneValue(x);
    if (isVecFloat(lane))
      return (c & VC_LOGIC) && mask;
    return (c & VC_LOGIC) && (mask || ((c & VC_CMP) && (fits(range(x), bits, false) || fits(range(x), bits, true))));
  }
  bool laneValue(Inst* x) {
    return inLoop(x) && (role[x->id] == 1 || (x->op == Op::Load && role[x->id] != WORD) || (x == iv && ivLane) || (x == step && stepLane));
  }
  bool operand(Inst* x) { return laneValue(x) || (invariant(x) && !role[x->id] && x != iv); }
  // a product by a power of two below the lane width, the constant on either
  // side: its shift count, -1 else (a shift needs no splat)
  RIVR_NOINLINE i32 mulShift(Inst* x) {
    if (x->op != Op::Mul)
      return -1;
    for (Inst* c : x->args)
      if (c->op == Op::Const && c->imm > 0 && !(c->imm & (c->imm - 1)) && (u64)c->imm < (1ull << (8 * S - 1)))
        return __builtin_ctzll((u64)c->imm);
    return -1;
  }
  // (the absolute difference of values that fit the bits fits them)
  bool extIsLane(Inst* x) {
    Inst *p, *q;
    u32 w = (u32)x->imm;
    return w >= 8 * S || fits(range(x->args[0]), w, x->op == Op::SExt) ||
           (x->op == Op::ZExt && absDiff(x->args[0], p, q) && fits(range(p), w, false) && fits(range(q), w, false));
  }

  RIVR_NOINLINE bool access(Inst* m) {
    bool st = m->op == Op::Store;
    Inst* v = st ? m->args[1] : m;
    u8 ty = v->ty;
    if (ty != IT_W && ty != IT_F16 && ty != IT_F32 && ty != IT_F64)
      return false;
    if (isFloatTy(ty) && m->size != floatBits(ty) / 8)
      return false;
    // float loops access their lane type (f16 elements converted in f32
    // lanes, f32 beside f64 ones in f64 lanes), integers beside them make
    // them mixed; integer loops choose their lanes from their accesses and
    // values (chooseLane)
    if (isFloatTy(ty)) {
      u8 fl = ty == IT_F64 ? (u8)IT_VF64 : (u8)IT_VF32;
      if (isVecFloat(flane) && fl != flane) {
        if (!(U.caps[IT_VF64 - IT_V8] & VC_HALF) || ty == IT_F16)
          return false;
        for (const Mem& e : mem)
          if (e.sz == 2)
            return false;
        fl = IT_VF64;
      }
      flane = fl;
    } else {
      ints = true;
      if (!isVecFloat(flane))
        flane = IT_V8;
    }
    mixed = ints && isVecFloat(flane);
    if (m->size > M.wordBits / 8 && !isFloatTy(ty))
      return false;
    Mem a{m, nullptr, 0, m->size, nullptr};
    if (!address(m->args[0], a)) {
      a.ix = nullptr;
      a.ineg = false;
      if (ty == IT_F16 || !strided(m->args[0], m->size, a.base, a.disp, a.st))
        return false;
    }
    if (a.rev) {
      if (U.align && !U.alignOpt)
        return false;
      reverse = true;
    }
    mem.push(a);
    return true;
  }
  static u8 laneType(u32 bytes) { return bytes == 1 ? (u8)IT_V8 : bytes == 2 ? (u8)IT_V16
                                                              : bytes == 4   ? (u8)IT_V32
                                                                             : (u8)IT_V64; }
  bool lanesFit(u32 bytes) { return vbytes() == 0 || vbytes() >= 2 * bytes; }
  // the lane ops of the body under lane type lane
  RIVR_NOINLINE bool opsFit() {
    subBytes = 0;
    if (!U.caps[lane - IT_V8])
      return false;
    if (!redsFit() || !groupsFit() || (dotOnly() && !reds.n))
      return false;
    sadTerms();
    // wide fixed-width SAD units (AVX2 32B, AVX-512 64B): use 16B/32B sub-width
    // for small bounded byte-SAD loops (e.g. 16x16 block motion search)
    if (U.bytes > 16 && !U.align && S == 1 && !groups.n && reds.n) {
      bool allAccw = true, hasStore = false;
      for (const Red& r : reds)
        allAccw &= r.accTy != 0;
      for (const Mem& m : mem)
        hasStore |= m.op->op == Op::Store;
      i64 t;
      if (allAccw && !hasStore && tripBound(t) && t >= 16 && t < (i64)U.bytes)
        subBytes = t >= 32 && U.bytes > 32 ? 32u : 16u;
    }
    // integers of a loop too short for one vector of the unit, of plain accesses:
    // a part of it (floats are left to SLP)
    if (vbytes() > 16 && !U.align && !isVecFloat(lane) && !reds.n && !groups.n && !ivLane && !reverse) {
      bool plain = true;
      for (const Mem& m : mem)
        plain &= m.st == 1 && !m.rev && m.sz == S;
      i64 t;
      if (plain && tripBound(t) && t >= (i64)std::max(16 / S, 4u) && t < (i64)(vbytes() / S))
        subBytes = t * S >= 32 ? 32u : 16u;
    }
    // counter lanes: a vector of i0 + j stepped by adds (fixed width), or VIota
    if (ivLane && (isVecFloat(lane) || !(caps() & VC_ADD) || (!U.bytes && !(caps() & VC_IOTA))))
      return false;
    for (u32 j = 0; j < mem.n; j++) {
      if (turned(mem[j]) && mem[j].sz != S)
        return false;
      if (mem[j].sz != S && !isVecFloat(lane) && !(caps() & VC_WIDEN) && (grp[j] == ~0u || groups[grp[j]].seg))
        return false;
      if (mixed) {
        const Mem& m = mem[j];
        bool narrow = m.op->op == Op::Store && m.op->args[1]->ty == IT_W && m.sz < S &&
                      (caps() & VC_FTOI) && (U.caps[laneType(S) - IT_V8] & VC_WIDEN);
        bool widen = m.op->op == Op::Load && m.op->ty == IT_W && m.sz < S &&
                     (caps() & VC_CVT) && (U.caps[laneType(S) - IT_V8] & VC_WIDEN);
        if (m.st != 1 || (m.sz != S && !narrow && !widen))
          return false;
      } else if (mem[j].sz != S && isVecFloat(lane) && !(caps() & VC_HALF))
        return false;
    }
    // Mixed loops use full-width or widening integer loads and may truncate integer stores.
    if (mixed && (!(caps() & (VC_CVT | VC_FTOI)) || (masked && !U.bytes) || ivLane || groups.n))
      return false;
    // lane masks: the logic of the lanes
    if (masked && !(caps() & VC_LOGIC))
      return false;
    for (Inst* x : seq) {
      bool sel = (x->op == Op::CondBr || x->op == Op::Select) && role[x->id] != 1 && !mmBranch(x) &&
                 !(role[x->id] == 5 && reds[chain[x->id]].minMax());
      if ((role[x->id] == 1 && !(dotDead.n && dotDead[x->id]) && !laneOp(x)) || (sel && !cond(x->args[0])))
        return false;
      // a switch's cases as equality masks of the value and the constants
      if (x->op == Op::Switch && mixed)
        return false;
      for (u32 k = 1; x->op == Op::Switch && k < x->args.n; k++) {
        Range a = range(x->args[0]), c = range(x->args[k]);
        u32 bits = 8 * S;
        if (!(caps() & VC_CMP) || x->args[k]->op != Op::Const ||
            !((fits(a, bits, false) && fits(c, bits, false)) || (fits(a, bits, true) && fits(c, bits, true))))
          return false;
      }
    }
    return true;
  }
  static bool isNonNegF16(Inst* k) { return k->op == Op::Const && k->ty == IT_F16 && (u64)k->imm <= 0x7c00u; }
  // f16 loops whose only float ops are max(x, k) with non-negative finite f16 k
  // (0x0000..0x7c00): signed 16-bit integer SMax matches IEEE f16 order
  RIVR_NOINLINE bool isF16MaxLoop() {
    if (flane != IT_VF32 || U.caps[IT_VF16 - IT_V8] || mixed || reds.n || groups.n || !mem.n ||
        !(U.caps[IT_V16 - IT_V8] & VC_SMIN))
      return false;
    auto okF16 = [&](Inst* v) { return laneValue(v) || v->op == Op::Const; };
    for (const Mem& m : mem) {
      u8 ty = m.op->op == Op::Store ? m.op->args[1]->ty : m.op->ty;
      if (m.sz != 2 || ty != IT_F16)
        return false;
      if (m.op->op == Op::Store && (!every[ri[m.op->bb->id]] || !okF16(m.op->args[1])))
        return false;
    }
    auto edgeFrom = [](Block* p, Block* join, Block*& brB, bool& isTrue) {
      if (p->term() && p->term()->op == Op::CondBr && p->term()->tgt[0] != p->term()->tgt[1] &&
          (p->term()->tgt[0] == join || p->term()->tgt[1] == join)) {
        brB = p;
        isTrue = p->term()->tgt[0] == join;
        return true;
      }
      if (p->preds.n == 1 && p->preds[0]->term() && p->preds[0]->term()->op == Op::CondBr &&
          p->preds[0]->term()->tgt[0] != p->preds[0]->term()->tgt[1] &&
          (p->preds[0]->term()->tgt[0] == p || p->preds[0]->term()->tgt[1] == p)) {
        brB = p->preds[0];
        isTrue = brB->term()->tgt[0] == p;
        return true;
      }
      return false;
    };
    bool hasMax = false;
    for (Inst* x : seq) {
      if (x->op == Op::Switch || x->op == Op::Select)
        return false;
      if (role[x->id] != 1)
        continue;
      if (x->op == Op::FMax) {
        if (x->ty != IT_F16 || !okF16(x->args[0]) || !okF16(x->args[1]) ||
            (!isNonNegF16(x->args[0]) && !isNonNegF16(x->args[1])))
          return false;
        hasMax = true;
      } else if (x->op == Op::FLt || x->op == Op::FLe) {
        if (x->args[0]->ty != IT_F16 || x->args[1]->ty != IT_F16 || !branchesOnly(x) || !okF16(x->args[0]) ||
            !okF16(x->args[1]) || (!isNonNegF16(x->args[0]) && !isNonNegF16(x->args[1])))
          return false;
        hasMax = true;
      } else if (x->op == Op::Phi) {
        if (x->ty != IT_F16 || x->args.n != 2 || !okF16(x->args[0]) || !okF16(x->args[1]))
          return false;
        Block *b0 = nullptr, *b1 = nullptr;
        bool t0 = false, t1 = false;
        if (!edgeFrom(x->bb->preds[0], x->bb, b0, t0) || !edgeFrom(x->bb->preds[1], x->bb, b1, t1) || b0 != b1 ||
            t0 == t1 || !every[ri[b0->id]])
          return false;
        Inst* c = b0->term()->args[0];
        if ((c->op != Op::FLt && c->op != Op::FLe) || (!isNonNegF16(c->args[0]) && !isNonNegF16(c->args[1])))
          return false;
        Inst *tv = t0 ? x->args[0] : x->args[1], *fv = t0 ? x->args[1] : x->args[0];
        if (tv != c->args[1] || fv != c->args[0])
          return false;
      } else {
        return false;
      }
    }
    return hasMax;
  }
  // floats: their accesses' lanes; integers: the narrowest lanes, at least
  // the widest access, that compute every value as the scalar code
  RIVR_NOINLINE bool chooseLane() {
    if (flane != IT_V8) {
      // f16 arithmetic in f16 lanes where the unit has them, else f32 lanes
      // of converted f16 elements
      bool half = flane == IT_VF32 && U.caps[IT_VF16 - IT_V8] && !mixed;
      for (const Mem& m : mem)
        half &= m.sz == 2;
      lane = IT_VF16;
      S = 2;
      if (half && lanesFit(S) && opsFit())
        return true;
      f16Max = isF16MaxLoop();
      if (f16Max) {
        lane = IT_V16;
        S = 2;
        if (lanesFit(S) && opsFit())
          return true;
        f16Max = false;
      }
      lane = flane;
      S = flane == IT_VF32 ? 4 : 8;
      if (lanesFit(S) && opsFit())
        return true;
      // f32 elements of a loop that computes in f64: converted in f64 lanes
      if (flane != IT_VF32 || mixed || !(U.caps[IT_VF64 - IT_V8] & VC_HALF))
        return false;
      for (const Mem& m : mem)
        if (m.sz != 4)
          return false;
      lane = IT_VF64;
      S = 8;
      return lanesFit(S) && opsFit();
    }
    u32 widest = least;
    for (const Mem& m : mem)
      widest = m.sz > widest ? m.sz : widest;
    for (S = widest; S <= M.wordBits / 8; S *= 2) {
      lane = laneType(S);
      i64 t;
      // no lanes that the loop's steps do not fill once
      if (lanesFit(S) && opsFit() && !(U.bytes && tripBound(t) && t < (i64)(vbytes() / S)))
        return true;
    }
    return false;
  }

  // strided accesses of an array, stride and kind form groups from their
  // lowest offset on, within a structure of st elements; stores write every
  // field once. Loads that read a gap at the end leave one element more.
  RIVR_NOINLINE bool interleave() {
    grp.assign(mem.n, ~0u);
    auto like = [&](const Mem& a, const Mem& b) {
      return a.base == b.base && a.st == b.st && a.sz == b.sz && (a.op->op == Op::Store) == (b.op->op == Op::Store);
    };
    for (u32 i = 0; i < mem.n; i++) {
      while (mem[i].st > 1 && grp[i] == ~0u) {
        u32 lo = i;
        for (u32 j = 0; j < mem.n; j++)
          if (grp[j] == ~0u && like(mem[i], mem[j]) && mem[j].disp < mem[lo].disp)
            lo = j;
        const Mem& s = mem[lo];
        Group g{s.base, s.disp, s.sz, s.st, 0, s.op->op == Op::Store, U.seg >= s.st, false, nullptr, nullptr, nullptr};
        for (u32 j = 0; j < mem.n; j++) {
          i64 d;
          if (grp[j] != ~0u || !like(s, mem[j]) || __builtin_sub_overflow(mem[j].disp, g.start, &d) ||
              d >= (i64)(g.st * g.sz) || d % g.sz)
            continue;
          u32 bit = 1u << (d / g.sz);
          if (g.store && (g.used & bit))
            return false;
          g.used |= bit;
          g.sign |= mem[j].op->sign;
          if (!g.first)
            g.first = mem[j].op;
          g.last = mem[j].op;
          grp[j] = groups.n;
        }
        if (g.store && g.used != (1u << g.st) - 1)
          return false;
        if (!g.store && !(g.seg && U.segUsed) && !(g.used >> (g.st - 1)))
          tail = 1;
        g.src = psrc.n;
        psrc.resize(psrc.n + g.st);
        groups.push(g);
      }
    }
    return true;
  }
  // packed structures: a power of two of bytes in each lane, fields taken
  // apart by shifts and masks, or put together by masks, shifts and or;
  // else permuted where the unit has byte permutes, or loaded at the
  // structure width and narrowed into lanes (VC_NARROW)
  bool packedNarrow(const Group& g) const { return !g.seg && !g.perm && !g.zip && !g.dotb && !g.store && g.st * g.sz > S; }
  RIVR_NOINLINE bool narrowFits(const Group& g) {
    u32 w = g.st * g.sz;
    if (g.store || isVecFloat(lane) || !U.bytes || (w & (w - 1)) || w <= S || w > M.wordBits / 8 || !lanesFit(w))
      return false;
    u32 cw = U.caps[laneType(w) - IT_V8];
    u32 need = g.sz == S ? (u32)VC_SHRL : (u32)(VC_SHRL | VC_LOGIC | (g.sign ? VC_SHL | VC_SHRA : 0u));
    if ((cw & need) != need)
      return false;
    for (u32 s = S; s < w; s *= 2)
      if (!(U.caps[laneType(s) - IT_V8] & VC_NARROW))
        return false;
    return true;
  }
  // Constant-weighted byte groups into i16 lanes. Pair sums must not
  // saturate; four-byte products accumulated in words narrow modulo 2^16.
  RIVR_NOINLINE bool dotbFits(Group& g, u32 gi) {
    if (g.store || g.sz != 1 || (g.st != 2 && g.st != DOT_BYTES) || g.sign)
      return false;
    auto dot = g.st == DOT_BYTES ? U.dot4 : (u8)VecUnit::NONE;
    if (S != 2 || isVecFloat(lane) || (U.bytes && U.bytes < 16) || (!U.bytes && (!dot || !U.exact)) ||
        (!dot && !(caps() & VC_DOTB)) || mixed)
      return false;
    Block* bb = g.first->bb;
    Vec<Inst*> loads;
    for (u32 j = 0; j < mem.n; j++) {
      if (grp[j] != gi)
        continue;
      if (mem[j].op->bb != bb)
        return false;
      loads.push(mem[j].op);
    }
    auto isLin = [&](Inst* u) {
      if (u->bb != bb || (aff.n && aff[u->id]))
        return false;
      if (u->op == Op::Add || u->op == Op::Sub || u->op == Op::Neg)
        return true;
      if (u->op == Op::Mul)
        return u->args[0]->op == Op::Const || u->args[1]->op == Op::Const;
      if (u->op == Op::Shl)
        return u->args[1]->op == Op::Const && u->args[1]->imm >= 0 && u->args[1]->imm < 16;
      return false;
    };
    // find a maximal linear root in bb whose DAG consumes every load of g;
    // stop if any store or memory-modifying op appears after g.first so
    // emitting VLoads at g.dotRoot never reorders a load past a store
    IdVec<u8> inTree;
    Vec<Inst*> nodes;
    bool seenFirst = false;
    for (Inst* cand : bb->insts) {
      if (cand == g.first)
        seenFirst = true;
      if (cand->dead || !seenFirst)
        continue;
      if (cand->op == Op::Store || cand->op == Op::VStore || isMemEffect(cand->op) || cand->vol)
        break;
      if (!isLin(cand))
        continue;
      bool maximal = false;
      for (Inst* u : cand->users)
        if (!dbg(u) && !isLin(u)) {
          maximal = true;
          break;
        }
      if (!maximal)
        continue;
      inTree.clear();
      inTree.resize(f->nextId);
      nodes.clear();
      i64 coeff[DOT_BYTES] = {};
      u64 constOff = 0;
      u32 seenLoads = 0, steps = 0;
      auto parse = [&](auto& self, Inst* x, u64 scale) -> bool {
        if (++steps > 64)
          return false;
        if (x->op == Op::Const) {
          constOff += scale * x->imm;
          return true;
        }
        if (!inLoop(x))
          return false;
        if (x->op == Op::Load) {
          u32 mi = memIdx(x);
          if (grp[mi] != gi)
            return false;
          if (!inTree[x->id]) {
            inTree[x->id] = 1;
            nodes.push(x);
            seenLoads++;
          }
          u32 pos = (u32)(mem[mi].disp - g.start);
          coeff[pos] = (i64)((u64)coeff[pos] + scale);
          return true;
        }
        if (!isLin(x))
          return false;
        if (!inTree[x->id]) {
          inTree[x->id] = 1;
          nodes.push(x);
        }
        if (x->op == Op::Add)
          return self(self, x->args[0], scale) && self(self, x->args[1], scale);
        if (x->op == Op::Sub)
          return self(self, x->args[0], scale) && self(self, x->args[1], -scale);
        if (x->op == Op::Neg)
          return self(self, x->args[0], -scale);
        if (x->op == Op::Mul) {
          bool c0 = x->args[0]->op == Op::Const;
          return self(self, x->args[c0 ? 1 : 0], scale * x->args[c0 ? 0 : 1]->imm);
        }
        return self(self, x->args[0], scale * (1ll << x->args[1]->imm));
      };
      if (!parse(parse, cand, 1) || seenLoads != loads.n)
        continue;
      bool ok = true;
      for (Inst* n : nodes) {
        if (n == cand)
          continue;
        for (Inst* u : n->users)
          if (!dbg(u) && !inTree[u->id]) {
            ok = false;
            break;
          }
        if (!ok)
          break;
      }
      if (!ok)
        continue;
      u32 nonzero = 0;
      for (u32 p = 0; p < g.st; p++)
        if (coeff[p])
          nonzero++;
      if (nonzero < 2)
        continue;
      // check unbiased (signed i8 coeffs) then biased (unsigned u8 coeffs, pixels ^ 0x80)
      bool canS = !dot || (dot & VecUnit::U8S8), canU = (dot & VecUnit::U8U8) != 0;
      bool unb = canS, bia = true;
      for (u32 p = 0; p < g.st; p++) {
        if (coeff[p] < -128 || coeff[p] > 127)
          unb = false;
        if (coeff[p] < 0 || coeff[p] > 255)
          bia = false;
      }
      for (u32 j = 0; !dot && j < g.st; j += 2) {
        i64 a = coeff[j], b = coeff[j + 1];
        i64 hi = 255 * (a > 0 ? a : 0) + 255 * (b > 0 ? b : 0);
        i64 lo = 255 * (a < 0 ? a : 0) + 255 * (b < 0 ? b : 0);
        if (hi > 32767 || lo < -32768)
          unb = false;
        if (a + b > 256)
          bia = false;
      }
      if (!unb && !bia)
        continue;
      g.dotUns = canU && bia;
      g.dotBias = !g.dotUns && !unb;
      i64 sumC = 0;
      for (u32 p = 0; p < countof(g.dotC); p++) {
        i64 c = p < g.st ? coeff[p] : 0;
        g.dotC[p] = (u8)c;
        sumC += c;
      }
      g.dotOff = (constOff + (g.dotBias ? 128 * sumC : 0)) & 0xffff;
      g.dotRoot = cand;
      g.dotVec = g.dotOffVec = nullptr;
      for (Inst* n : nodes)
        dotDead[n->id] = 1;
      return true;
    }
    return false;
  }
  // products and extensions (those prodTerm looks through) that only sums of
  // products read are consumed by their VAccW (uses follow their operation in seq)
  RIVR_NOINLINE void prodNodes() {
    IdVec<u8> term;  // extensions of whole terms; a product below others is a factor
    term.resize(f->nextId);
    for (u32 j = seq.n; j-- > 0;) {
      Inst* x = seq[j];
      if (role[x->id] != 1 || !(x->op == Op::Mul || widens(x, 16)))
        continue;
      bool own = true, whole = true, sum = false;
      for (Inst* u : x->users) {
        if (dbg(u))
          continue;
        bool in = role[u->id] == 5 && reds[chain[u->id]].prod;
        sum = true;
        own &= in || dotDead[u->id] == 2;
        whole &= in || term[u->id];
      }
      if (!sum || !own || (x->op == Op::Mul && !whole))
        continue;
      dotDead[x->id] = 2;
      term[x->id] = whole && isExt(x);
    }
  }
  // a wide sum's single term, the absolute difference of byte lanes that only it
  // adds: one fused VAccW of the two vectors (VecUnit::sad), its nodes consumed
  RIVR_NOINLINE void sadTerms() {
    if (U.dotw)
      prodNodes();
    for (Inst* x : seq) {
      if (!U.sad || role[x->id] != 5 || x->op != Op::Add || !reds[chain[x->id]].accTy || reds[chain[x->id]].prod || x != reds[chain[x->id]].root ||
          role[x->args[0]->id] + role[x->args[1]->id] != 4 + 1)
        continue;
      Inst *t = redX(x), *p, *q;
      Vec<Inst*> nodes;
      auto strip = [&](Inst* v) {
        while (isExt(v)) {
          nodes.push(v);
          v = v->args[0];
        }
        nodes.push(v);
      };
      strip(t);
      t = nodes.back();
      if (!absDiff(t, p, q))
        continue;
      if (t->op == Op::Abs)
        strip(t->args[0]);
      else
        for (u32 k = 0; k < 3; k++)
          strip(t->args[k]);
      bool own = true;
      for (Inst* n : nodes)
        for (Inst* u : n->users) {
          bool in = u == x || dbg(u);
          for (Inst* m : nodes)
            in |= u == m;
          own &= in;
        }
      for (Inst* n : nodes)
        if (own)
          dotDead[n->id] = 2;
    }
  }
  RIVR_NOINLINE bool groupsFit() {
    u32 c = caps();
    dotDead.clear();
    dotDead.resize(f->nextId);
    dotSign = nullptr;
    for (Group& g : groups)
      g.perm = g.zip = g.copy = g.dotb = g.dotUns = false;
    for (u32 gi = 0; gi < groups.n; gi++)
      shiftCopy(gi);
    for (u32 gi = 0; gi < groups.n; gi++) {
      Group& g = groups[gi];
      if (g.copy)
        continue;
      u32 w = g.st * g.sz, need = g.store ? VC_SHL | VC_LOGIC : VC_SHRL | VC_LOGIC | (g.sign ? VC_SHL | VC_SHRA : 0u);
      g.dotRoot = g.dotVec = g.dotOffVec = nullptr;
      if (dotbFits(g, gi)) {
        g.dotb = true;
        continue;
      }
      if (g.seg || (!isVecFloat(lane) && !(w & (w - 1)) && w <= S && (w == S || (c & VC_WIDEN)) && (c & need) == need))
        continue;
      if (permFits(g)) {
        g.perm = true;
        continue;
      }
      if (zipFits(g)) {
        g.zip = true;
        continue;
      }
      if (!narrowFits(g))
        return false;
    }
    // copies permuted at once where that takes no more permutes
    Vec<Part> ps;
    for (Group& g : groups) {
      if (!g.perm || !g.store)
        continue;
      u32 direct = 0, at_once = 0;
      for (u32 q = 0; q < pieces(g); q++) {
        storeParts(g, q, false, ps);
        direct += ps.n;
        storeParts(g, q, true, ps);
        at_once += ps.n;
      }
      g.copy = at_once <= direct;
    }
    return true;
  }
  u32 fieldOf(u32 j) const { return (u32)((mem[j].disp - groups[grp[j]].start) / mem[j].sz); }
  // the value stored to field p of group g
  RIVR_NOINLINE Inst* stored(const Group& g, u32 p) {
    for (u32 j = 0; j < mem.n; j++)
      if (grp[j] != ~0u && &groups[grp[j]] == &g && fieldOf(j) == p)
        return mem[j].op->args[1];
    return nullptr;
  }
  // the group's load that x is (its mem index, else ~0u)
  u32 groupLoad(Inst* x) {
    u32 j = x->op == Op::Load && inBody(x) ? memIdx(x) : ~0u;
    return j < grp.n && grp[j] != ~0u ? j : ~0u;
  }
  // load x of a group is only copied: its field is not needed by itself
  RIVR_NOINLINE bool onlyCopied(Inst* x) {
    for (Inst* u : x->users)
      if (!dbg(u) && !(u->op == Op::Store && u->args[1] == x && inBody(u) && grp[memIdx(u)] != ~0u && groups[grp[memIdx(u)]].copy))
        return false;
    return true;
  }
  // the group's sources live to its last member or copy
  RIVR_NOINLINE u32 lastUse(u32 gi, const IdVec<u32>& at) {
    u32 e = at[groups[gi].last->id];
    for (u32 j = 0; j < mem.n; j++)
      if (u32 l = mem[j].op->op == Op::Store && grp[j] != ~0u && groups[grp[j]].copy ? groupLoad(mem[j].op->args[1]) : ~0u; l != ~0u && grp[l] == gi)
        e = std::max(e, at[groups[grp[j]].last->id]);
    return e;
  }

  // a store group of the fields (or constants) of one load group of the same
  // structure, of a power of two of bytes in a lane: per distance between a
  // field's places a shift of the whole structures and a mask
  struct Move {
    static constexpr bool relocatable = true;
    i32 up;
    u64 mask;
  };
  RIVR_NOINLINE u32 moves(const Group& g, Vec<Move>& ms, u64& konst) {
    u32 w = 8 * g.sz, src = ~0u;
    auto place = [&](u32 p) { return w * (M.bigEndian ? g.st - 1 - p : p); };
    ms.clear();
    konst = 0;
    for (u32 p = 0; p < g.st; p++) {
      Inst* v = stored(g, p);
      u64 field = lowMask(w) << place(p);
      if (v->op == Op::Const && !isFloatTy(v->ty)) {
        konst |= (u64)v->imm << place(p) & field;
        continue;
      }
      u32 l = groupLoad(v);
      if (l == ~0u || (src != ~0u && grp[l] != src) || mem[l].st != g.st || mem[l].sz != g.sz)
        return ~0u;
      src = grp[l];
      i32 up = (i32)place(p) - (i32)place(fieldOf(l));
      u32 k = 0;
      while (k < ms.n && ms[k].up != up)
        k++;
      if (k == ms.n)
        ms.push(Move{up, 0});
      ms[k].mask |= field;
    }
    return src;
  }
  // the shift alone leaves the fields of m
  static bool shiftOnly(const Move& m, u32 bits) {
    u64 all = lowMask(bits);
    return m.mask == (m.up < 0 ? all >> -m.up : all << m.up & all);
  }
  RIVR_NOINLINE void shiftCopy(u32 gi) {
    Group& g = groups[gi];
    u32 w = g.st * g.sz;
    if (!g.store || g.seg || U.perm || !U.bytes || mixed || (w & (w - 1)) || w <= S || w > M.wordBits / 8 || !lanesFit(w))
      return;
    const u32 need = VC_SHL | VC_SHRL | VC_LOGIC;
    Vec<Move> ms;
    u64 konst;
    u32 src = (U.caps[laneType(w) - IT_V8] & need) == need ? moves(g, ms, konst) : ~0u;
    if (src == ~0u)
      return;
    g.copy = true;
    for (u32 j = 0; j < mem.n && g.copy; j++)
      if (grp[j] == src)
        for (Inst* u : mem[j].op->users)
          g.copy &= dbg(u) || (u->op == Op::Store && u->args[1] == mem[j].op && inBody(u) && grp[memIdx(u)] == gi);
    groups[src].copy = g.copy;
  }
  // structures of a power of two of fields, as whole vectors of fields zipped:
  // loads of lanes, stores of fields put together in lanes first
  RIVR_NOINLINE bool zipFits(const Group& g) {
    if (!(U.zip[!g.store] & S) || !U.bytes || U.maxBytes() != 16 || mixed || (g.st & (g.st - 1)) || g.sz > S || g.st * g.sz <= S)
      return false;
    return g.sz == S || (g.store && !isVecFloat(lane) && (caps() & (VC_SHL | VC_LOGIC)) == (VC_SHL | VC_LOGIC));
  }
  // operations of a zipped group's member
  RIVR_NOINLINE u32 zipCost(const Group& g, Inst* x) {
    u32 n = g.st * g.sz / S;
    return x != (g.store ? g.last : g.first) ? 0 : 3 * (g.st - n) + n * (log2u(n) + 1);
  }
  RIVR_NOINLINE u32 copyCost(const Group& g, Inst* x) {
    u32 ratio = g.st * g.sz / S;
    if (!g.store)
      return x == g.first ? ratio : 0;
    if (x != g.last)
      return 0;
    Vec<Move> ms;
    u64 konst;
    moves(g, ms, konst);
    u32 n = ms.n + (konst != 0);
    for (const Move& m : ms)
      n += (m.up != 0) + !shiftOnly(m, 8 * g.st * g.sz);
    return ratio * n;
  }

  // a permuted vector: source vectors (indices of psrc, or a store's fields
  // from FIELD on) by their controls, or'ed together
  // every access is of a permuted group, all of structures of one size that a
  // block holds whole, and no lane order counts: whole vectors take the place
  // of the windows' blocks, in all groups alike
  RIVR_NOINLINE bool looseOrder() {
    if (!U.bytes || U.bytes == U.perm || reverse || ivLane || inds.n || hasDep())
      return false;
    for (u32 j = 0; j < mem.n; j++)
      if (grp[j] == ~0u || !groups[grp[j]].perm || mem[j].st * mem[j].sz != mem[0].st * mem[0].sz)
        return false;
    for (const Red& r : reds)
      if (!M.assoc && isFloat(r) && !r.minMax())
        return false;
    u32 w = mem.n ? mem[0].st * mem[0].sz : 0;
    return w >= S && U.perm % w == 0;
  }
  static constexpr u32 FIELD = 1u << 31;
  struct Part {
    static constexpr bool relocatable = true;
    u32 from;
    Vec<u8> c;
  };
  RIVR_NOINLINE static Vec<u8>& addPart(Vec<Part>& ps, u32 from, const Vec<u8>& c) {
    ps.push(Part{from, {}});
    for (u8 x : c)
      ps.back().c.push(x);
    return ps.back().c;
  }
  RIVR_NOINLINE void loadParts(const Group& g, u32 pos, bool top, Vec<Part>& ps) {
    Vec<u8> c;
    ps.clear();
    for (u32 q = 0; q < pieces(g); q++)
      if (permCtl(g, pos, top, q, c))
        addPart(ps, g.src + q, c);
  }
  // piece q of a store; copy: fields that are loads' from the loads' sources
  RIVR_NOINLINE void storeParts(const Group& g, u32 q, bool copy, Vec<Part>& ps) {
    Vec<u8> c, d;
    ps.clear();
    for (u32 p = 0; p < g.st; p++) {
      if (!permCtl(g, p, false, q, c))
        continue;
      Inst* x = copy ? stored(g, p) : nullptr;
      u32 l = x ? groupLoad(x) : ~0u;
      const Group* s = l != ~0u ? &groups[grp[l]] : nullptr;
      if (!s || !s->perm || (x->sign && g.sz > s->sz)) {
        addPart(ps, FIELD | p, c);
        continue;
      }
      for (u32 o = 0; o < pieces(*s); o++) {
        if (!permCtl(*s, fieldOf(l), false, o, d))
          continue;
        u32 k = 0, e = 0;
        while (e < U.perm && (c[e] >= U.perm || d[c[e]] >= U.perm))
          e++;
        if (e == U.perm)
          continue;
        while (k < ps.n && ps[k].from != s->src + o)
          k++;
        if (k == ps.n)
          addPart(ps, s->src + o, c).fill((u8)(0x80 + U.perm));
        for (; e < U.perm; e++)
          if (c[e] < U.perm && d[c[e]] < U.perm)
            ps[k].c[e] = d[c[e]];
      }
    }
  }
  // two parts that one VZip makes: its lanes, imm and the first part
  RIVR_NOINLINE bool zipOf(const Vec<Part>& ps, u32& sz, u32& imm, u32& first) {
    if (ps.n != 2 || U.perm != 16)
      return false;
    for (first = 0; first < 2; first++)
      for (imm = 0; imm < 4; imm++)
        for (sz = 1; sz <= 8; sz *= 2) {
          u32 n = U.perm / sz, k = 0;
          for (; k < U.perm && (U.zip[imm >> 1] & sz); k++) {
            u32 e = k / sz, hi = imm < 2 ? e & 1 : e >= n / 2, from = imm < 2 ? e / 2 + imm * n / 2 : e % (n / 2) * 2 + (imm & 1);
            if (ps[first ^ hi].c[k] != from * sz + k % sz || ps[first ^ hi ^ 1].c[k] < U.perm)
              break;
          }
          if (k == U.perm)
            return true;
        }
    return false;
  }
  RIVR_NOINLINE u32 partOps(const Vec<Part>& ps) {
    u32 sz, imm, first;
    return zipOf(ps, sz, imm, first) ? 1 : ps.n;
  }
  RIVR_NOINLINE void partCtls(const Vec<Part>& ps) {
    u32 sz, imm, first;
    if (!zipOf(ps, sz, imm, first))
      for (const Part& p : ps)
        ctlIndex(p.c);
  }
  RIVR_NOINLINE Inst* permuted(Block* b, u8 ty, const Vec<Part>& ps, const Vec<Inst*>& fs) {
    u32 sz, imm, first;
    auto src = [&](const Part& p) { return p.from & FIELD ? fs[p.from & ~FIELD] : psrc[p.from]; };
    if (zipOf(ps, sz, imm, first)) {
      Inst* v = make(b, Op::VZip, laneType(sz), src(ps[first]), src(ps[first ^ 1]));
      v->imm = imm;
      return v;
    }
    Inst* v = nullptr;
    for (const Part& p : ps)
      v = make(b, Op::VPerm, ty, src(p), ctl(p.c), v);
    return v;
  }
  // fields of sz bytes into lanes of S: floats as they are, integers extended
  // (signed ones placed at the lanes' top and shifted back) or truncated
  RIVR_NOINLINE bool permFits(const Group& g) {
    if (!U.perm || (U.realign && g.store) || !U.bytes || S > U.perm || g.sz > S || mixed || (isVecFloat(lane) && U.fpBytes))
      return false;
    if (g.store && window(g) < U.perm && !U.permPart)
      return false;
    if (isVecFloat(lane))
      return g.sz == S;
    return g.store || !g.sign || g.sz == S || (caps() & VC_SHRA);
  }

  // permuted groups (Nuzman, Rosen and Zaks; the 128-bit inserts and in-lane
  // shuffles of AoS to SoA in Intel's optimization manual): block j of perm
  // bytes holds lanes j * B .. j * B + B - 1, B = perm / S, whose structures
  // are a window of w = B * st * sz bytes; the sources are its blocks of perm
  // bytes (the last one ending at the window's end), read for every block of
  // the vector (VLoad aux 4) and permuted into fields, or stored from pieces
  // permuted from the fields (VStore aux 4)
  u32 window(const Group& g) const { return U.perm / S * g.st * g.sz; }
  u32 pieces(const Group& g) const { return (window(g) + U.perm - 1) / U.perm; }
  RIVR_NOINLINE u32 srcOff(const Group& g, u32 q) const {
    u32 w = window(g);
    return w > U.perm && q + 1 == pieces(g) ? w - U.perm : q * U.perm;
  }
  // the control of source q for field pos of a load (top: the field at the
  // lanes' top), or of piece q from field pos for a store, the window's
  // bytes from their first source; false if it has no byte
  RIVR_NOINLINE bool permCtl(const Group& g, u32 pos, bool top, u32 q, Vec<u8>& c) {
    u32 PB = U.perm, sz = g.sz, ss = g.st * sz, w = window(g), lo = top ? S - sz : 0;
    bool be = M.bigEndian, any = false;
    c.resize(PB);
    for (u32 k = 0; k < PB; k++) {
      c[k] = (u8)(0x80 + PB);
      if (g.store) {
        u32 wi = srcOff(g, q) + k, r = wi % ss;
        if (wi >= w || r / sz != pos)
          continue;
        u32 es = be ? sz - 1 - r % sz : r % sz;
        c[k] = (u8)(wi / ss * S + (be ? S - 1 - es : es));
        any = true;
        continue;
      }
      u32 e = k % S, sg = be ? S - 1 - e : e;
      if (sg < lo || sg >= lo + sz)
        continue;
      u32 es = sg - lo, wi = k / S * ss + pos * sz + (be ? sz - 1 - es : es), o = 0;
      while (wi >= srcOff(g, o) + PB)
        o++;
      if (o != q)
        continue;
      c[k] = (u8)(wi - srcOff(g, q));
      any = true;
    }
    return any;
  }
  bool top(const Group& g, Inst* x) const { return x->sign && S > g.sz; }
  // the loads of permuted groups read past their last field: elements left
  // to the scalar loop
  RIVR_NOINLINE void permTail() {
    for (const Group& g : groups) {
      if (g.dotb) {
        if (!(g.used >> (g.st - 1) & 1) && tail < 1)
          tail = 1;
        continue;
      }
      if (!g.perm || g.store)
        continue;
      u32 hi = 0, w = window(g), ss = g.st * g.sz;
      for (u32 p = 0; p < g.st; p++)
        hi = g.used >> p & 1 ? p : hi;
      u32 over = (g.st - 1 - hi) * g.sz + (w < U.perm ? U.perm - w : 0), t = (over + ss - 1) / ss;
      tail = t > tail ? t : tail;
    }
  }
  // the index of control c among the loop's (added if new)
  RIVR_NOINLINE u32 ctlIndex(const Vec<u8>& c) {
    u32 PB = U.perm, n = ctlBytes.n / PB;
    for (u32 j = 0; j < n; j++) {
      bool eq = true;
      for (u32 k = 0; k < PB && eq; k++)
        eq = ctlBytes[j * PB + k] == c[k];
      if (eq)
        return j;
    }
    for (u8 x : c)
      ctlBytes.push(x);
    ctlInst.push(nullptr);
    return n;
  }
  // the control that reverses the lanes of a block
  RIVR_NOINLINE Vec<u8> revCtl() const {
    Vec<u8> c;
    for (u32 k = 0; k < U.perm; k++)
      c.push((u8)((U.perm - S - k / S * S) + k % S));
    return c;
  }
  RIVR_NOINLINE Inst* reversed(Block* b, Inst* v) {
    if (!U.reverse)
      return make(b, Op::VPerm, v->ty, v, ctl(revCtl()));
    Inst* r = make(b, Op::VReverse, v->ty, v);
    r->size = (u8)vbytes();
    return r;
  }
  // the controls of the permutes
  RIVR_NOINLINE u32 permCtls() {
    ctlBytes.clear();
    ctlInst.clear();
    Vec<u8> c;
    Vec<Part> ps;
    for (u32 j = 0; j < mem.n; j++) {
      if (turned(mem[j]) && !U.reverse)
        ctlIndex(revCtl());
      if (grp[j] == ~0u || !groups[grp[j]].perm)
        continue;
      const Group& g = groups[grp[j]];
      if (!g.store && !onlyCopied(mem[j].op)) {
        loadParts(g, fieldOf(j), top(g, mem[j].op), ps);
        partCtls(ps);
      }
      for (u32 q = 0; mem[j].op == g.last && g.store && q < pieces(g); q++) {
        storeParts(g, q, g.copy, ps);
        partCtls(ps);
      }
    }
    for (Inst* x : seq)
      if (!x->dead && x->op == Op::Bswap && U.perm && !U.bswap)
        for (u32 w : {S, (u32)narrow[x->id]})
          if (w) {
            swapCtl((u32)x->imm, w, c);
            ctlIndex(c);
          }
    return ctlInst.n;
  }
  bool anyPerm() const {
    for (const Group& g : groups)
      if (g.perm || g.dotb)
        return true;
    return false;
  }
  // a read-only vector constant in .rodata, deduplicated by prefix and bytes
  RIVR_NOINLINE Inst* rodataVec(Vec<u8>&& data, u8 ty, u32 sz, u32 lanes, std::string_view pfx, Block* at = nullptr) {
    if (!at)
      at = G;
    u32 align = U.align > U.bytes ? U.align : U.bytes;
    Inst* a = mkW(at, Op::Global);
    a->imm = rodataGlobal(M, std::move(data), align, pfx);
    Inst* v = make(at, Op::VLoad, ty, a, k(at, lanes));
    v->size = (u8)sz;
    v->aux = 2;
    return v;
  }
  // the control vector of bytes c (repeated in each block), a constant of
  // the module, in G
  RIVR_NOINLINE Inst* ctl(const Vec<u8>& c) {
    u32 j = ctlIndex(c);
    if (ctlInst[j])
      return ctlInst[j];
    Vec<u8> data;
    for (u32 r = 0; r < U.bytes / U.perm; r++)
      for (u8 x : c)
        data.push(x);
    return ctlInst[j] = rodataVec(std::move(data), IT_V8, 1, U.bytes, ".Lvperm");
  }

  // r = phi(init, root): r's users in the loop and theirs up to root (its
  // chain) are operations r op x of one kind (Sub: r the minuend), phis of
  // the body's joins and selects (r unchanged on some paths or lanes) and
  // extensions of one kind (ext, applied after the loop: on every path from
  // an operation to root, and init extended unless root is one); only root
  // feeds r, r may be used after the loop
  bool isChain(Inst* y, Inst* r, u32 id) { return y == r || (role[y->id] == 5 && chain[y->id] == id); }
  Inst* redX(Inst* o) { return role[o->args[0]->id] == 4 || role[o->args[0]->id] == 5 ? o->args[1] : o->args[0]; }
  static bool isExt(Inst* x) { return x->op == Op::SExt || x->op == Op::ZExt; }
  static bool isFloat(const Red& r) { return isFloatTy(r.phi->ty); }
  static Op comb(const Red& r) { return r.minMax() ? r.mm : r.op->op == Op::Sub ? Op::Add
                                                        : r.op->op == Op::FSub  ? Op::FAdd
                                                                                : r.op->op; }
  // the accumulator's identity in lanes: all ones for And, else zero
  // (+0.0 for float sums: reassociation ignores the sign of zero, as GCC's)
  RIVR_NOINLINE Inst* ident(const Red& r) {
    if (!isFloat(r) && r.minMax()) {
      u64 top = 1ull << (8 * S - 1);
      bool sg = r.mm == Op::SMin || r.mm == Op::SMax, max = r.mm == Op::SMax || r.mm == Op::UMax;
      return mkV(G, Op::VSplat, k(G, max ? (sg ? (i64)(0 - top) : 0) : (i64)(sg ? top - 1 : 2 * top - 1)));
    }
    if (!isFloat(r))
      return make(G, Op::VSplat, aty(r), k(G, r.op->op == Op::And ? -1 : 0));
    Inst* z = make(G, Op::Const, r.phi->ty);
    z->imm = !r.minMax() ? 0 : encodeFloat(r.phi->ty, r.mm == Op::FMax ? -HUGE_VAL : HUGE_VAL);
    return dotOnly() ? z : mkV(G, Op::VSplat, z);
  }
  // min or max(x, acc); scalar floats: acc unless x is beyond it, whichever is a NaN
  // (lanes start at infinity), by the bits where the target has no FMin
  RIVR_NOINLINE Inst* minMax(Block* b, Op op, u8 ty, Inst* x, Inst* acc) {
    if (!isFloatTy(ty))
      return make(b, op, ty, x, acc);
    if ((M.features & FT_FMINMAX) && M.fminmaxModes) {
      Inst* r = make(b, op, ty, x, acc);
      r->imm = !isVecFloat(ty) || hasFMinMax(M, FMM_ORD) ? FMM_ORD : hasFMinMax(M, FMM_NUM) ? FMM_NUM
                                                                                            : FMM_IEEE;
      return r;
    }
    bool max = op == Op::FMax;
    Inst *lt = mkW(b, Op::FLt, max ? acc : x, max ? x : acc), *a = mkW(b, Op::Bitcast, acc);
    Inst* _h0 = mkW(b, Op::Sub, k(b, 0), lt);
    Inst* d = mkW(b, Op::And, mkW(b, Op::Xor, mkW(b, Op::Bitcast, x), a), _h0);
    return make(b, Op::Bitcast, ty, mkW(b, Op::Xor, a, d));
  }
  // a VRed's word, modulo the lanes' width: logic and unsigned extremes clear
  // the bits above, signed extremes extend the sign
  RIVR_NOINLINE Inst* redWord(Block* b, const Red& r, Inst* s) {
    Op op = comb(r);
    if (op == Op::Add || isFloat(r) || 8 * S >= M.wordBits)
      return s;
    if (op != Op::SMin && op != Op::SMax)
      return mkW(b, Op::And, s, k(b, (i64)((1ull << (8 * S)) - 1)));
    Inst* x = mkW(b, Op::SExt, s);
    x->imm = 8 * S;
    return x;
  }
  RIVR_NOINLINE Inst* join(Block* b, const Red& r, u8 ty, Inst* acc, Inst* x) {
    return r.minMax() ? minMax(b, r.mm, ty, x, acc) : make(b, comb(r), ty, acc, x);
  }
  // root = x < r ? x : r or r < x ? x : r (<=: the same but for zeros'
  // signs): FMin or FMax, a select, or a join after blocks of branches only;
  // integers by SMin, SMax, UMin, UMax and signed or unsigned compares
  RIVR_NOINLINE bool minMaxReduction(Inst* r) {
    Inst *u = r->args[pb], *c = nullptr, *x = nullptr;
    bool fl = isFloatTy(r->ty);
    if ((fl && !M.minMax) || !inBody(u) || !always(u->bb) || role[u->id] || u == r)
      return false;
    Red red{r, u, nullptr, u, nullptr};
    if (fl ? u->op == Op::FMin || u->op == Op::FMax : u->op == Op::SMin || u->op == Op::SMax || u->op == Op::UMin || u->op == Op::UMax) {
      if ((u->args[0] == r) == (u->args[1] == r))
        return false;
      x = u->args[u->args[0] == r];
      red.mm = u->op;
    } else if (u->op == Op::Select && u->args[2] == r) {
      c = u->args[0];
      x = u->args[1];
    } else if (u->op == Op::Phi && u->args.n == 2) {
      u32 rk = u->args[1] == r;
      x = u->args[1 - rk];
      Block *d[2] = {u->bb->preds[0], u->bb->preds[1]}, *b = nullptr;
      for (Inst* i : u->bb->insts)
        if (!i->dead && i->op == Op::Phi && i != u)
          return false;
      // the branch: above a block of only a branch on each edge that has one
      auto above = [&](Block* q) {
        if (q->preds.n != 1 || q == E)
          return q;
        for (Inst* i : q->insts)
          if (!i->dead && !dbg(i) && i->op != Op::Br && !constLike(i))
            return q;
        return q->preds[0];
      };
      Block* top[2] = {above(d[0]), above(d[1])};
      b = top[0] == top[1] ? top[0] : top[0] == d[1] ? d[1]
                                  : top[1] == d[0]   ? d[0]
                                                     : nullptr;
      Inst* t = b ? b->term() : nullptr;
      if (!t || !inLoop(t) || !always(b) || t->op != Op::CondBr || t->tgt[0] == t->tgt[1] || u->args[rk] != r)
        return false;
      Block* from = d[1 - rk];
      if (t->tgt[0] != (from == b ? u->bb : from))
        return false;
      c = t->args[0];
      for (Inst* i : c->users)
        if (!dbg(i) && i != t)
          return false;
    } else {
      return false;
    }
    if (c) {
      bool sg = c->op == Op::LtS || c->op == Op::LeS;
      if ((fl ? c->op != Op::FLt && c->op != Op::FLe : !sg && c->op != Op::LtU && c->op != Op::LeU) || !inBody(c) || role[c->id] ||
          !((c->args[0] == r && c->args[1] == x) || (c->args[0] == x && c->args[1] == r)))
        return false;
      for (Inst* i : c->users)
        if (!dbg(i) && i != u && i->op != Op::CondBr)
          return false;
      bool max = c->args[0] == r;
      red.mm = fl ? (max ? Op::FMax : Op::FMin) : sg ? (max ? Op::SMax : Op::SMin)
                                              : max  ? Op::UMax
                                                     : Op::UMin;
    }
    if (x == r || !x)
      return false;
    for (Inst* i : r->users)
      if (!dbg(i) && inLoop(i) && i != u && i != c)
        return false;
    for (Inst* i : u->users)
      if (!dbg(i) && i != r)
        return false;
    if (fl && !(M.features & FT_FMINMAX) && 8 * (r->ty == IT_F32 ? 4u : 8u) > M.wordBits)
      return false;
    red.with = x;
    role[r->id] = 4;
    for (Inst* i : {u, c})
      if (i) {
        role[i->id] = 5;
        chain[i->id] = reds.n;
      }
    // the blocks between the branch and the join do nothing
    if (u->op == Op::Phi)
      for (Block* p : u->bb->preds)
        every[ri[p->id]] = 1;
    masked = false;
    for (u8 e : every)
      masked |= !e;
    reds.push(red);
    return true;
  }
  struct DepCand {
    Inst* b;
    Inst* a;
    Inst* add;
    Inst* ext;
    Inst* src;
    bool pre;
  };
  // float sums (FAdd, FSub): partial sums in lanes when associative, or
  // ordered IEEE-754 sum onto a scalar accumulator when the unit has VC_OREDF
  RIVR_NOINLINE bool reduction(Inst* r, const Vec<DepCand>& deps) {
    bool fl = (r->ty == IT_F32 || r->ty == IT_F64) &&
              (M.assoc || (U.caps[(r->ty == IT_F32 ? IT_VF32 : IT_VF64) - IT_V8] & VC_OREDF));
    if ((r->ty == IT_F32 || r->ty == IT_F64 || r->ty == IT_W) && minMaxReduction(r))
      return true;
    if (r->ty != IT_W && !fl)
      return false;
    auto isDepUse = [&](Inst* v, Inst* y) {
      for (const DepCand& d : deps)
        if (d.a == r && d.src == v && d.add == y)
          return true;
      return false;
    };
    Inst* u = r->args[pb];
    u32 id = reds.n;
    Red red{r, nullptr, nullptr, u, nullptr};
    role[r->id] = 4;
    Vec<Inst*> work;
    work.push(r);
    while (work.n) {
      Inst* v = work.back();
      work.pop();
      for (Inst* y : v->users) {
        if (dbg(y) || isDepUse(v, y))
          continue;
        if (!inLoop(y)) {
          if (v == r)
            continue;
          return false;
        }
        if (y == r) {
          if (v != u)
            return false;
          continue;
        }
        if (v == u || (role[y->id] == 5 && chain[y->id] != id))
          return false;
        if (role[y->id] == 5)
          continue;
        if (role[y->id] || !inBody(y))
          return false;
        if (fl && (isExt(y) || y->op == Op::Phi || y->op == Op::Select))
          return false;
        if (isExt(y)) {
          if (red.ext && (red.ext->op != y->op || red.ext->imm != y->imm))
            return false;
          if (!red.ext)
            red.ext = y;
        } else if (y->op != Op::Phi && y->op != Op::Select) {
          bool ok = fl ? y->op == Op::FAdd || y->op == Op::FSub
                       : y->op == Op::Add || y->op == Op::Sub || y->op == Op::Xor || y->op == Op::Or || y->op == Op::And;
          if (!ok || (red.op && red.op->op != y->op))
            return false;
          if (!red.op)
            red.op = y;
        }
        role[y->id] = 5;
        chain[y->id] = id;
        work.push(y);
      }
    }
    if (!red.op || role[u->id] != 5)
      return false;
    // ordered IEEE-754 float sum: a single op directly on the phi (no reassociation)
    if (fl && !M.assoc && (u != red.op || (u->args[0] != r && u->args[1] != r)))
      return false;
    // phis and selects of chain nodes only (not a select's condition);
    // operations of one chain operand (Sub: the minuend) and an x outside
    // it; in reverse order, whether every path to root passes an extension
    IdVec<u8> extd;
    extd.resize(f->nextId);
    for (u32 j = seq.n; j-- > 0;) {
      Inst* x = seq[j];
      if (role[x->id] != 5 || chain[x->id] != id)
        continue;
      bool sel = x->op == Op::Select, all = x != u;
      for (Inst* y : x->users)
        all &= dbg(y) || isDepUse(x, y) || (role[y->id] == 5 && extd[y->id]);
      extd[x->id] = isExt(x) || all;
      if (x->op == Op::Phi || sel) {
        for (u32 k = 0; k < x->args.n; k++)
          if (isChain(x->args[k], r, id) != (!sel || k > 0))
            return false;
      } else if (!isExt(x) && (isChain(x->args[1], r, id) == isChain(x->args[0], r, id) ||
                               ((x->op == Op::Sub || x->op == Op::FSub) && !isChain(x->args[0], r, id)) ||
                               (red.ext && !extd[x->id]))) {
        return false;
      }
    }
    if (red.ext && !isExt(u) && !fits(range(r->args[1 - pb]), (u32)red.ext->imm, red.ext->op == Op::SExt))
      return false;
    reds.push(red);
    return true;
  }
  // reductions in lanes of S bytes: sums need whole words or at least their
  // extension's bits or the low bits their users read (the scalar result is
  // modulo those), logic operations values that fit, and an and its initial
  // value too (lanes without updates keep the identity, ones of the lane's
  // width only); units with partial vectors reduce per vector (VC_RED), or
  // narrow sums of whole vectors in lanes (sums only)
  // reduction q on a dot product unit: a sum of adds only, in loops that
  // store nothing (copies gain nothing)
  RIVR_NOINLINE bool dotSum(u32 q) {
    if (!dotOnly() || !U.bytes)
      return false;
    for (const Mem& m : mem)
      if (m.op->op == Op::Store || m.st > 1)
        return false;
    for (Inst* x : seq)
      if (role[x->id] == 5 && chain[x->id] == q && x->op != Op::FAdd)
        return false;
    return true;
  }
  RIVR_NOINLINE bool redsFit() {
    flushAt = 0;
    for (u32 q = 0; q < reds.n; q++) {
      Red& r = reds[q];
      r.accTy = 0;
      r.perTerm = r.prod = false;
      u32 c = caps(), bits = 8 * S;
      bool add = r.op->op == Op::Add || r.op->op == Op::Sub;
      if (isFloat(r)) {
        if (!isVecFloat(lane) || laneTy(lane) != r.phi->ty)
          return false;
        if (r.minMax()) {
          if (!(c & VC_FMIN) || (!U.bytes && !U.redMax))
            return false;
          continue;
        }
        if (!M.assoc) {
          if (U.bytes || !(c & VC_OREDF))
            return false;
          continue;
        }
        if ((!(c & VC_FADD) && !dotSum(q)) || (!U.bytes && !(c & VC_RED)))
          return false;
        continue;
      }
      // integer minima and maxima: values that fit the lanes as the compare reads
      // them (fixed width: whole vectors only, the lanes' extreme to start)
      if (r.minMax()) {
        bool sg = r.mm == Op::SMin || r.mm == Op::SMax;
        if (isVecFloat(lane) || (!U.bytes && !U.redMax) || !(sg && U.bytes ? vecOp(M, r.mm, lane) : c & (sg ? VC_SMIN : VC_UMIN)) || !exact(r.with, sg))
          return false;
        continue;
      }
      // a sum of bytes into wider accumulator lanes (VAccW) adds no lanes itself
      bool wide = r.op->op == Op::Add && S == 1 && U.accw && U.accw <= M.wordBits / 8 && bits < M.wordBits;
      if (isVecFloat(lane) || (!(c & (add ? VC_ADD : VC_LOGIC)) && !wide) || (!U.bytes && !(c & VC_RED)))
        return false;
      if (r.dep != ~0u && !U.bytes && (!(c & VC_MUL) || !(c & VC_IOTA)))
        return false;
      if (bits >= M.wordBits)
        continue;
      // lowBits: the optimizer's demanded bits (Opt::narrow) of r and its users
      u32 low = r.phi->lowBits;
      if (r.ext && (!low || r.ext->imm < low))
        low = (u32)r.ext->imm;
      if (add && (!low || low > bits || !(c & VC_ADD))) {
        if (r.dep != ~0u || isDepBase(q))
          return false;
        u32 at = !(c & VC_ADD) ? 0 : low && low <= bits ? ~0u
                                                        : narrowSteps(q, bits);
        // bytes in wider accumulator lanes, flushed only where those do not
        // hold the bits the sum needs
        if (!at && wide) {
          r.accTy = laneType(U.accw);
          // (terms of bytes 0 to 255 only: VAccW adds them unsigned)
          at = termsFit(q) ? narrowSteps(q, 8 * U.accw, U.accw) : 0;
          if (at && (low ? low : M.wordBits) <= 8 * U.accw)
            at = ~0u;
        }
        if (!at && (low ? low : M.wordBits) <= 32 && prodTerms(q)) {
          r.accTy = IT_V32;
          r.prod = true;
          continue;
        }
        if (!at)
          return false;
        if (at != ~0u) {
          r.exactSum = true;
          // If the loop has a known constant trip count that cannot overflow
          // the narrow accumulator lanes, skip strip-mining flushes.
          bool fitsKnown = false;
          u64 tr;
          if (cmp && trips(tr)) {
            u64 lanes = U.bytes ? (u64)(vbytes() / S) : 1;
            u64 steps = (tr + lanes - 1) / lanes;
            if (steps <= at)
              fitsKnown = true;
          }
          if (!fitsKnown)
            flushAt = flushAt && flushAt < at ? flushAt : at;
        }
        continue;
      }
      if (r.op->op == Op::And && (!low || low > bits) && !fits(range(r.phi->args[1 - pb]), bits, false))
        return false;
    }
    // the chunks of a flushed loop are added to the words
    for (u32 q = 0; flushAt && q < reds.n; q++)
      if (comb(reds[q]) != Op::Add)
        return false;
    for (Inst* x : seq)
      if (role[x->id] == 5 && !reds[chain[x->id]].minMax() && x->op != Op::Phi && x->op != Op::Select && !isExt(x) && x->op != Op::Add &&
          x->op != Op::Sub && !isVecFloat(lane) && 8 * S < M.wordBits && !fits(range(redX(x)), 8 * S, false))
        return false;
    return true;
  }

  // a sum of nonnegative bounded terms in lanes of bits: exact for the vector
  // steps until a lane could wrap, at least the four copies' step
  RIVR_NOINLINE u32 narrowSteps(u32 id, u32 bits, u32 group = 1) {
    if (reds[id].op->op != Op::Add)
      return 0;
    u64 per = 0;
    for (Inst* x : seq) {
      if (role[x->id] != 5 || chain[x->id] != id || x->op != Op::Add)
        continue;
      Range a = range(redX(x));
      if (!a.ok || a.lo < 0 || a.hi >= (1ll << 8 * S))
        return 0;
      per += (u64)a.hi * group;
    }
    u64 at = per ? lowMask(bits) / per : ~0u;
    return at >= 4 ? (u32)(at < ~0u ? at : ~0u - 1) : 0;
  }

  // an extension from bits or more that leaves x modulo 2^32, where x fits signed ones
  bool widens(Inst* x, u32 bits) {
    if (!isExt(x) || x->imm < bits || x->op == Op::SExt || x->imm >= 32)
      return isExt(x) && x->imm >= bits;
    Range a = range(x->args[0]);
    return a.ok && a.lo >= 0;
  }
  Inst* unext(Inst* x, u32 bits) {
    while (widens(x, bits))
      x = x->args[0];
    return x;
  }
  // a term modulo 2^32, the product of p and q that fit signed halfwords
  RIVR_NOINLINE bool prodTerm(Inst* t, Inst*& p, Inst*& q) {
    t = unext(t, 32);
    if (t->op != Op::Mul || role[t->id] != 1)
      return false;
    p = unext(t->args[0], 16);
    q = unext(t->args[1], 16);
    return operand(p) && operand(q) && fits(range(p), 16, true) && fits(range(q), 16, true);
  }
  // whether sum id only adds such products, one after the other
  RIVR_NOINLINE bool prodTerms(u32 id) {
    if (!U.dotw || S != 2 || mixed)
      return false;
    Inst *p, *q;
    for (Inst* x : seq)
      if (role[x->id] == 5 && chain[x->id] == id && !(isExt(x) && x->imm >= 32) && (x->op != Op::Add || !prodTerm(redX(x), p, q)))
        return false;
    return true;
  }
  // whether a step's terms of sum id reach its wider accumulator exactly: their
  // sum on every path fits a lane the unit adds, or each is added on its own (no joins)
  RIVR_NOINLINE bool termsFit(u32 id) {
    u64 all = 0;
    bool joins = false, adds = false;
    for (Inst* x : seq)
      if (role[x->id] == 5 && chain[x->id] == id) {
        joins |= x->op == Op::Phi || x->op == Op::Select;
        if (x->op != Op::Add)
          continue;
        all += (u64)range(redX(x)).hi;
        Inst* c = x->args[role[x->args[0]->id] < 4];
        while (isExt(c))
          c = c->args[0];
        adds |= c != reds[id].phi;
      }
    reds[id].perTerm = all > lowMask(8 * S) || (adds && !(caps() & VC_ADD));
    return !reds[id].perTerm || !joins;
  }

  // the body from E: the blocks reached without passing H, at most MAXB, no
  // cycles, entered only from H, left only by the latch's branch back to H
  static const u32 MAXB = 16;
  RIVR_NOINLINE bool region() {
    for (u32 k = 0; k < f->blocks.n; k++)
      f->blocks[k]->id = k;
    Vec<u8> st;  // 1 on the search path, 2 done
    st.assign(f->blocks.n, 0);
    Vec<Block*> path, post;
    Vec<u32> next;
    path.push(E);
    next.push(0);
    st[E->id] = 1;
    u32 count = 1;
    while (path.n) {
      Block* b = path.back();
      if (next.back() == b->succs.n) {
        st[b->id] = 2;
        post.push(b);
        path.pop();
        next.pop();
        continue;
      }
      Block* s = b->succs[next.back()++];
      if (s == H || st[s->id] == 2)
        continue;
      if (st[s->id] == 1 || ++count > MAXB)
        return false;
      st[s->id] = 1;
      path.push(s);
      next.push(0);
    }
    ri.assign(f->blocks.n, ~0u);
    for (u32 j = post.n; j-- > 0;) {
      ri[post[j]->id] = R.n;
      R.push(post[j]);
    }
    L = R.back();
    if (L->succs.n != 1 || L->succs[0] != H || E->preds.n != 1)
      return false;
    for (Block* b : R) {
      Inst* t = b->term();
      if (!t || (t->op != Op::Br && t->op != Op::CondBr && t->op != Op::Switch))
        return false;
      eoff.push(eoff.n ? eoff.back() + R[eoff.n - 1]->succs.n : 0);
      for (Block* s : b->succs)
        if (s == H && b != L)
          return false;
      for (Block* p : b->preds)
        if (b == E ? p != H : ri[p->id] == ~0u)
          return false;
    }
    eoff.push(eoff.back() + L->succs.n);
    // the blocks every path passes, which run for all lanes
    Vec<u8> one;
    one.resize(R.n);
    every.resize(R.n);
    for (u32 j = 0; j < R.n; j++) {
      one.fill(0);
      one[j] = 1;
      every[j] = cuts(one);
      masked |= !every[j];
    }
    return true;
  }
  // whether every path from E to L passes a block of blocked (by R index):
  // in topological order, the blocks reached avoiding them
  RIVR_NOINLINE bool cuts(const Vec<u8>& blocked) {
    Vec<u8> seen;
    seen.resize(R.n);
    for (u32 j = 0; j < R.n; j++) {
      bool reach = !j;
      for (Block* p : R[j]->preds)
        reach |= j && seen[ri[p->id]];
      seen[j] = reach && !blocked[j];
    }
    return !seen[R.n - 1];
  }

  // accesses of conditional blocks run for all lanes: loads of a location
  // that every path accesses (masked loads: not yet); a location stored in
  // them needs a store on every path and no load of it, the lanes' last
  // values are stored once, at its last store (masked stores: not yet)
  RIVR_NOINLINE bool predicated() {
    slast.assign(mem.n, ~0u);
    if (!masked)
      return true;
    Vec<u8> blk;
    blk.resize(R.n);
    auto loc = [&](u32 j, u32 k) {
      if (grp[j] != ~0u || grp[k] != ~0u)
        return grp[j] == grp[k] && mem[j].disp == mem[k].disp;
      return same(mem[j], mem[k]) && mem[j].disp == mem[k].disp && mem[j].sz == mem[k].sz;
    };
    for (u32 j = 0; j < mem.n; j++) {
      bool st = mem[j].op->op == Op::Store;
      if (always(mem[j].op->bb) || slast[j] != ~0u)
        continue;
      if (st && grp[j] != ~0u)
        return false;
      blk.fill(0);
      u32 last = j;
      for (u32 k = 0; k < mem.n; k++) {
        if (!loc(j, k))
          continue;
        if (st && mem[k].op->op == Op::Load)
          return false;
        blk[ri[mem[k].op->bb->id]] = 1;
        last = k;
      }
      if (!cuts(blk)) {
        if (grp[j] == ~0u)
          return false;
        // a structure whose first element every path loads: all but the last one
        blk.fill(0);
        for (u32 k = 0; k < mem.n; k++)
          if (grp[k] == grp[j] && mem[k].disp == groups[grp[j]].start)
            blk[ri[mem[k].op->bb->id]] = 1;
        if (!cuts(blk))
          return false;
        tail = tail ? tail : 1;
      }
      if (st)
        for (u32 k = 0; k < mem.n; k++)
          if (loc(j, k))
            slast[k] = last;
    }
    return true;
  }

  // one preheader (LoopSimplify) for several edges into the header from
  // outside, or for a P that runs in a loop before, so code before H runs once
  // (own: a block of its own unless P leads nowhere else)
  void preheader(bool own = false) {
    if (H->preds.n == 2 && (P->succs.n == 1 || (!own && !otherLoop(f, P, H, &loops))))
      return;
    Vec<u32> ks;
    for (u32 k = 0; k < H->preds.n; k++)
      if (H->preds[k] != L)
        ks.push(k);
    P = splitEdges(M, f, H, ks, nullptr, H->term()->loc);
  }

  // the loop's iterations where both bounds are constants
  bool trips(u64& tr) {
    return i0 && isC(i0) && isC(n) &&
           constTrips(i0->imm, 1, n->imm, LoopTest::LT, false, cmp->op == Op::LtS, cmp->imm ? (u32)cmp->imm : M.wordBits, false, tr);
  }

  // the counter: from i0 by 1 (step, maybe extended: inc) while below n
  RIVR_NOINLINE bool counter(const LoopTest& lt, u32 pb) {
    this->pb = pb;
    iv = lt.a;
    n = lt.b;
    if (!invariant(n))
      return false;
    i0 = P ? iv->args[1 - pb] : nullptr;
    inc = iv->args[pb];
    // a 32-bit counter of a 64-bit target is extended after its increment;
    // the vector loop stays below n, so it never needs that when n fits 32 bits
    step = inc;
    if ((inc->op == Op::SExt || inc->op == Op::ZExt) && inc->imm == 32 && M.wordBits == 64) {
      bool s = inc->op == Op::SExt;
      Range rn = range(n, 4), ri = initRange(4);
      bool fits32 = (cmp->imm == 32 ||
                     (rn.ok && rn.lo >= (s ? INT32_MIN : 0ll) && rn.hi <= (s ? (i64)INT32_MAX : (i64)UINT32_MAX)) ||
                     (n->zeroAbove && n->zeroAbove <= (s ? 31 : 32))) &&
                    ri.ok && ri.lo >= (s ? INT32_MIN : 0ll) && ri.hi <= (s ? (i64)INT32_MAX : (i64)UINT32_MAX);
      if (fits32)
        step = inc->args[0];
    }
    AddRec r;
    return inBody(step) && always(step->bb) && addRec(iv, step, r) && r.konst() && r.step->imm == 1;
  }
  RIVR_NOINLINE bool analyze(Block* h) {
    LoopTest lt;
    if (!headerTest(h, lt))
      return false;
    H = h;
    Inst* t = H->term();
    cmp = lt.cmp;
    E = t->tgt[0];
    X = lt.X;
    if (E == H || X == E || X == H || !region())
      return false;
    u32 pb = irEdgeFrom(H, L);
    if (pb == ~0u)
      return false;
    P = H->preds.n == 2 ? H->preds[1 - pb] : nullptr;
    // record invariant ops of the header and the body's entry (each step runs
    // both) to hoist into P if transformation proceeds; pure ones, which do
    // not trap where the loop runs no step
    headerHoist.clear();
    for (Block* hb : {H, E})
      for (Inst* x : hb->insts) {
        bool pure = x->op == Op::Add || x->op == Op::Sub || x->op == Op::Mul || x->op == Op::And || x->op == Op::Or ||
                    x->op == Op::Xor || x->op == Op::Shl || x->op == Op::ShrL || x->op == Op::ShrA || x->op == Op::SExt ||
                    x->op == Op::ZExt;
        bool inv = !x->dead && (constLike(x) || (pure && x != cmp));
        for (Inst* a : x->args)
          inv &= !inLoop(a) || isHoisted(a);
        if (inv)
          headerHoist.push(x);
      }
    // the counter, compared, and reductions
    Vec<Inst*> phis;
    for (Inst* x : H->insts) {
      if (x->dead || dbg(x) || x == cmp || x == t || x->op == Op::Const || isHoisted(x))
        continue;
      if (x->op != Op::Phi)
        return false;
      if (x != lt.a)
        phis.push(x);
    }
    if (!counter(lt, pb))
      return false;
    for (Block* b : R) {
      bstart.push(seq.n);
      for (Inst* x : b->insts)
        if (!x->dead)
          seq.push(x);
    }
    bstart.push(seq.n);
    role.assign(f->nextId, 0);
    chain.resize(f->nextId);
    role[inc->id] = role[step->id] = 3;
    // detect dependent running sums b += a_next (or b += a) before tracing base reductions
    Vec<DepCand> deps;
    auto isDepPhi = [&](Inst* p) {
      for (const DepCand& d : deps)
        if (d.b == p)
          return true;
      return false;
    };
    for (Inst* b : phis) {
      if (b->ty != IT_W)
        continue;
      Inst *u = b->args[pb], *ext = nullptr, *add = u;
      if (!inBody(u) || !always(u->bb))
        continue;
      if (isExt(u)) {
        bool ok = true;
        for (Inst* y : u->users)
          ok &= dbg(y) || y == b;
        if (!ok)
          continue;
        ext = u;
        add = u->args[0];
        if (!inBody(add) || !always(add->bb))
          continue;
      }
      if (add->op != Op::Add || add->ty != IT_W)
        continue;
      bool bOk = true, addOk = true;
      for (Inst* y : b->users)
        if (!dbg(y) && inLoop(y) && y != add)
          bOk = false;
      for (Inst* y : add->users)
        if (!dbg(y) && y != (ext ? ext : b))
          addOk = false;
      if (!bOk || !addOk)
        continue;
      Inst* src = add->args[0] == b ? add->args[1] : add->args[1] == b ? add->args[0]
                                                                       : nullptr;
      if (!src || src == b)
        continue;
      for (Inst* a : phis) {
        if (a == b || a->ty != IT_W)
          continue;
        Inst* au = a->args[pb];
        if (src == a) {
          deps.push(DepCand{b, a, add, ext, src, true});
          break;
        }
        if (src == au || (isExt(au) && src == au->args[0])) {
          deps.push(DepCand{b, a, add, ext, src, false});
          break;
        }
      }
    }
    for (const DepCand& d : deps)
      if (isDepPhi(d.a))
        return false;
    for (Inst* r : phis)
      if (!isDepPhi(r) && !reduction(r, deps))
        return false;
    for (const DepCand& d : deps) {
      u32 aid = ~0u;
      for (u32 q = 0; q < reds.n; q++)
        if (reds[q].phi == d.a)
          aid = q;
      if (aid == ~0u || isFloat(reds[aid]) || reds[aid].op->op != Op::Add)
        return false;
      // base truncation narrower than b's demanded width breaks the modular identity
      if (reds[aid].ext) {
        u32 bLow = d.ext ? (u32)d.ext->imm : d.b->lowBits;
        if (!bLow || bLow > (u32)reds[aid].ext->imm)
          return false;
      }
      u32 bid = reds.n;
      Red red{d.b, d.add, d.ext, d.b->args[pb], nullptr};
      red.dep = aid;
      red.pre = d.pre;
      role[d.b->id] = 4;
      role[d.add->id] = 5;
      chain[d.add->id] = bid;
      if (d.ext) {
        role[d.ext->id] = 5;
        chain[d.ext->id] = bid;
      }
      reds.push(red);
    }
    // memory accesses first, they fix the lane type and the address nodes
    for (Inst* x : seq) {
      if (isMemEffect(x->op))
        return false;
      if ((x->op == Op::Load || x->op == Op::Store) && (x->vol || offElem(M, x) || !access(x)))
        return false;
    }
    if (!mem.n)
      return false;
    for (Inst* x : seq)
      if (!(dbg(x) || constLike(x) || isHoisted(x) || role[x->id] || x->op == Op::Load || x->op == Op::Store || x->op == Op::Br ||
            x->op == Op::CondBr || x->op == Op::Switch))
        role[x->id] = 1;
    // an address part that lanes read too is computed for both
    auto addrUse = [&](Inst* u, Inst* x) {
      return role[u->id] == 2 || ((u->op == Op::Load || u->op == Op::Store) && u->args[0] == x && (u->op == Op::Load || u->args[1] != x));
    };
    IdVec<u8> dual;
    dual.assign(f->nextId, 0);
    for (u32 j = seq.n; j-- > 0;)
      if (role[seq[j]->id] == 2)
        for (Inst* u : seq[j]->users)
          if (!dbg(u) && inLoop(u) && !addrUse(u, seq[j]))
            dual[seq[j]->id] = role[seq[j]->id] = 1;
    // operands and users stay within their roles, nothing escapes the loop
    auto laneUse = [&](Inst* u, Inst* x) {
      return role[u->id] == 1 || role[u->id] == 5 || (u->op == Op::Store && u->args[1] == x && u->args[0] != x) ||
             ((u->op == Op::CondBr && u->bb != H) || (u->op == Op::Switch && u->args[0] == x));
    };
    for (u32 j = 0; j < H->insts.n + seq.n; j++) {
      Inst* x = j < H->insts.n ? H->insts[j] : seq[j - H->insts.n];
      if (x->dead || dbg(x) || isHoisted(x))
        continue;
      if (role[x->id] >= 4)
        continue;  // reductions, checked already
      for (Inst* u : x->users) {
        if (dbg(u))
          continue;
        if (!inLoop(u) && !constLike(x)) {
          if (x == iv) {
            ivOut = true;
            continue;
          }
          return false;
        }
        if (x == iv) {
          if (u == cmp || role[u->id] == 3 || role[u->id] == 2)
            continue;
          if (!laneUse(u, x))
            return false;
          ivLane = true;
          continue;
        }
        if (role[x->id] == 3) {
          if (u == iv || u == inc || role[u->id] == 2)
            continue;
          if (x != step || !laneUse(u, x))
            return false;
          stepLane = ivLane = true;
          continue;
        }
        if (role[x->id] == 2 && !addrUse(u, x))
          return false;
      }
      // lane values feed lane operations, stored values and branches only
      if (role[x->id] == 1 || x->op == Op::Load)
        for (Inst* u : x->users)
          if (!dbg(u) && !laneUse(u, x) && !(dual[x->id] && addrUse(u, x)))
            return false;
      if (role[x->id] == 1) {
        bool count = wordCount(x);
        for (u32 k = 0; k < (count ? 1u : x->args.n); k++)
          if (!operand(x->args[k]))
            return false;
      }
      bool br = (x->op == Op::CondBr && x->bb != H && !mmBranch(x)) || x->op == Op::Switch;
      if ((x->op == Op::Store || br) && !operand(x->args[x->op == Op::Store]))
        return false;
    }
    for (Inst* x : seq)
      if (role[x->id] == 5 && reds[chain[x->id]].dep == ~0u && x->op != Op::Phi && !isExt(x) &&
          !operand(reds[chain[x->id]].minMax() ? reds[chain[x->id]].with : x->op == Op::Select ? x->args[0]
                                                                                               : redX(x)))
        return false;
    ranges.resize(f->nextId);
    ranged.assign(f->nextId, 0);
    // in body order: each value's operands are known already, only values
    // outside the loop are depth limited
    for (Inst* x : seq)
      range(x);
    blocks = reverse && !ivLane && !hasDep();
    for (const Mem& m : mem)
      blocks &= m.rev;
    for (const Red& r : reds)
      blocks &= M.assoc || !isFloat(r) || r.minMax();
    if (reverse && !blocks && (!U.bytes || (!U.reverse && U.perm != U.bytes)))
      return false;
    return interleave() && predicated() && chooseLane();
  }

  // x of a store of min(max(x, lo), hi) to narrower elements of those bounds,
  // where the unit's packs saturate to them
  RIVR_NOINLINE Inst* clamped(Inst* st, bool& uns) {
    Inst* v = st->args[1];
    u32 bits = 8 * st->size;
    if (!U.packSat || S > 4 || st->size >= S || isVecFloat(lane))
      return nullptr;
    // of what is not negative the minimum is an unsigned one
    auto isMin = [](Inst* v) { return v->op == Op::SMin || v->op == Op::UMin; };
    Inst* w = isMin(v) || v->op == Op::SMax ? v->args[0] : nullptr;
    if (!w || (isMin(v) ? w->op != Op::SMax : w->op != Op::SMin) || !isC(v->args[1]) || !isC(w->args[1]))
      return nullptr;
    i64 hi = (isMin(v) ? v : w)->args[1]->imm, lo = (isMin(v) ? w : v)->args[1]->imm;
    uns = !lo && bits == 8 && hi == 255;
    return uns || (v->op != Op::UMin && lo == -hi - 1 && hi == (i64)lowMask(bits - 1)) ? w->args[0] : nullptr;
  }

  // the cost model (a step's cost per lane against the scalar cost, the
  // run-time checks against a known small trip count):
  // operations cost one, widening accesses one per halving of the lanes,
  // compares and selects their mask operations; setup: the guards of both
  // fixed width loops, six per overlap check, the splats
  RIVR_NOINLINE u32 vcost(Inst* x) {
    if (pairs[x->id] == PAIR_IN)
      return x->op == Op::Mul;
    if (dotDead.n && dotDead[x->id]) {
      for (const Group& g : groups)
        if (g.dotb && g.dotRoot == x)
          return g.st == 4 ? 6 : 2;
      return 0;
    }
    u32 c = 1;
    if (role[x->id] == 5 && reds[chain[x->id]].dep != ~0u)
      return isExt(x) ? 0 : U.bytes ? 1
                                    : 3;
    u32 g = x->op == Op::Load || x->op == Op::Store ? grp[memIdx(x)] : ~0u;
    if (g != ~0u && groups[g].perm)
      return permCost(groups[g], x);
    if (g != ~0u && groups[g].zip)
      return zipCost(groups[g], x);
    if (g != ~0u && groups[g].copy)
      return copyCost(groups[g], x);
    if (g != ~0u && packedNarrow(groups[g]))
      return narrowCost(groups[g], x);
    if (x->op == Op::Load || x->op == Op::Store) {
      c += find(x)->rev;
      u32 sz = x->size;
      for (u32 w = sz; w && w < S && (!isVecFloat(lane) || mixed); w *= 2)
        c += U.widenCost;
    } else if (x->op == Op::FToI && M.wordBits > 8 * S && x->size != 4) {
      c += U.cmpCost + 1;
    } else if (x->op == Op::Bswap && !narrow[x->id] && !U.perm) {
      c = U.bswap ? 1 + (x->imm < 8 * S) : x->imm < 8 * S ? 4
                                                          : 3;
    } else if (anyCmp(x->op)) {
      c = U.cmpCost;
    } else if (x->op >= Op::DivS && x->op <= Op::RemU && S == 4 && U.bytes) {
      c = 3;  // products of the even and the odd lanes
    } else if (LaneMulHigh h; highShift(x, h)) {
      c = (S == 4 && U.bytes ? 3 : 1) + (mulRound(h) || (h.sh == 8 * S && !h.round) ? 0 : h.sh > 8 * S ? 1 + h.round
                                                                                                       : 2 + 2 * h.round);
    } else if (x->op == Op::Select || (x->op == Op::Phi && x->bb != H)) {
      c = 2;
    } else if (isExt(x) && !extIsLane(x)) {
      c = 2;
    }
    return c;
  }
  // a packed-narrow group's member: w / S source vectors at the first load,
  // field extraction in each, and w / S - 1 narrowing packs
  RIVR_NOINLINE u32 narrowCost(const Group& g, Inst* x) {
    u32 w = g.st * g.sz, ratio = w / S, pos = (u32)((find(x)->disp - g.start) / g.sz);
    u32 fw = 8 * g.sz, wbits = 8 * w, sh = fw * (M.bigEndian ? g.st - 1 - pos : pos);
    u32 ext = g.sz == S ? (u32)(sh != 0) : x->sign ? (u32)(wbits - sh - fw != 0) + 1
                                                   : (u32)(sh != 0) + (sh + fw < wbits);
    return (x == g.first ? ratio : 0) + ratio * ext + (ratio - 1);
  }
  // a permuted group's member: its permutes (and the shift back of a field
  // at the lanes' top), the sources' or pieces' blocks of each vector at the
  // first load or the last store (a piece of the window's tail by pieces of
  // 8, 4, 2 and 1 bytes)
  RIVR_NOINLINE u32 permCost(const Group& g, Inst* x) {
    u32 blocks = looseOrder() ? 1 : U.bytes / U.perm, n = 0;
    Vec<Part> ps;
    if (x->op == Op::Load) {
      if (x == g.first)
        n = pieces(g) * blocks;
      if (onlyCopied(x))
        return n;
      loadParts(g, fieldOf(memIdx(x)), top(g, x), ps);
      return n + partOps(ps) + top(g, x);
    }
    if (x != g.last)
      return 0;
    for (u32 q = 0; q < pieces(g); q++) {
      u32 w = window(g) - srcOff(g, q);
      storeParts(g, q, g.copy, ps);
      n += partOps(ps) + blocks * (w < U.perm ? __builtin_popcount(w) : 1);
    }
    return n;
  }
  // the largest trip count a range bounds (false: none)
  RIVR_NOINLINE bool tripBound(i64& t) {
    Range a = initRange(16), b = range(n);
    return a.ok && b.ok && !__builtin_sub_overflow(b.hi, a.lo, &t);
  }
  bool fewTrips(i64 m) {
    i64 t;
    return tripBound(t) && t < m;
  }
  // structures of whole vectors only copied, each loaded before it is stored:
  // SLP does that without checks
  RIVR_NOINLINE bool copiesVectors() {
    auto pos = [&](u32 j) { return mem[j].disp - groups[grp[j]].start; };
    for (u32 j = 0; j < mem.n; j++) {
      const Mem& s = mem[j];
      if (!U.bytes || grp[j] == ~0u || s.sz < SLP_LANE || s.st * s.sz % SLP_BYTES)
        return false;
      if (s.op->op != Op::Store)
        continue;
      Inst* v = s.op->args[1];
      u32 l = v->op == Op::Load && inBody(v) ? memIdx(v) : ~0u;
      if (l == ~0u || grp[l] == ~0u || mem[l].st != s.st || mem[l].sz != s.sz || pos(l) != pos(j))
        return false;
      for (u32 k = j; k < mem.n; k++)
        if (grp[k] == grp[l] && pos(k) / SLP_BYTES == pos(j) / SLP_BYTES)
          return false;
    }
    return mem.n && !reds.n;
  }
  static const u32 PAYBACK = 8, FEW = 64;  // steps
  static constexpr u32 UNROLL_COST = 128;
  static constexpr u32 CACHE_LINE = 64;
  RIVR_NOINLINE bool profitable() {
    u64 sc = 2, vc = 2, ctl = 2, L = (vbytes() ? vbytes() : 16) / S, K = rolled;
    for (Inst* x : seq) {
      if (dbg(x) || x->op == Op::Const || x->op == Op::Br || (x->op == Op::Phi && x->bb == H) || x == inc || x == cmp ||
          x->op == Op::CondBr)
        continue;
      sc++;
      bool addr = role[x->id] == 2 || role[x->id] == 3;
      ctl += addr;
      vc += addr ? 1 : vcost(x);
    }
    // scalable: the VLen of each step, a reduction per vector of reductions
    // not in lanes (VRed, the move to a word, the add)
    if (!U.bytes)
      vc += 1 + (flushAt ? 0 : 3 * (u64)reds.n);
    cost = vc;
    // the checks before the loop count: against a bounded trip count, else
    // they pay within PAYBACK steps (their pairs grow with the stores squared)
    u64 setup = 4 + 6 * (u64)nchecks + nsplats;
    i64 t;
    if (copiesVectors())
      return false;
    if (tripBound(t) && t < (i64)(FEW * L)) {
      if (t < 0)
        return false;
      // units of aligned accesses only: the alignment checks and their versions
      // cost more than one vector step saves (the T4240: motion search); without
      // realignment misaligned arrays take the scalar loop after them, in all
      // the steps of a small count (a BF561: 4x the scalar code's cycles); loads
      // that all realign without checks (ralAll) need only a step
      u32 min = U.realign && !U.ralSad ? 2 : 64;
      if (ralAll)
        min = 1;
      if (U.align && !U.alignOpt && t < min * (i64)L)
        return false;
      // a known count of up to two steps unrolls, the vector step too: no branches, constant addresses
      Range a = initRange(16), b = range(n);
      if (t <= 2 * (i64)L && a.lo == a.hi && b.lo == b.hi) {
        sc -= ctl;
        vc -= ctl;
      }
      // each array's alignment test, and the scalar steps up to an aligned address: half a vector on average
      bool tests = U.align && !U.alignOpt && !ralAll;
      setup += tests ? 6 * (u64)mem.n : 0;
      u64 steps = ((u64)t - (tests ? L / 2 : 0)) / L;
      return setup + steps * vc + ((u64)t - steps * L) * sc < (u64)t * sc;
    }
    // fields: unrolled both ways, the scalar code's loads are operands of its operations
    for (const Group& g : groups)
      if (g.zip && ctl) {
        sc -= ctl;
        vc -= ctl;
        ctl = 0;
      }
    // a re-rolled loop against the original's step of K copies
    u64 was = L * (sc * K - 2 * (K - 1)), now = vc * K;
    return now < was && (!nchecks || setup * K < PAYBACK * (was - now));
  }

  // --- transformation ---

  RIVR_NOINLINE Block* block() {
    Block* b = f->newBlock(H);
    f->cfgEpoch++;
    return b;
  }
  // an invariant value in block b: constants, slots and globals of the loop are copied
  RIVR_NOINLINE Inst* use(Inst* x, Block* b) {
    if (!inLoop(x))
      return x;
    if (b == G && inG[x->id])
      return inG[x->id];
    Inst* y = make(b, x->op, x->ty);
    y->imm = x->imm;
    if (b == G)
      inG[x->id] = y;
    return y;
  }
  RIVR_NOINLINE Inst* splat(Inst* x) {
    u8 vt = vty(x);
    auto widen = [&](Block* b) {
      if (f16Max && x->ty == IT_F16 && x->op == Op::Const)
        return k(b, (i16)x->imm);
      if (x->ty == halfTy() && vt == lane) {
        u8 lt = laneTy(lane);
        if (x->op == Op::Const) {
          Inst* v = make(b, Op::Const, lt);
          v->imm = encodeFloat(lt, decodeFloat(x->ty, x->imm));
          return v;
        }
        return make(b, Op::FConv, lt, use(x, b));
      }
      return use(x, b);
    };
    if (x->id < remat.n && remat[x->id])
      return make(curB, Op::VSplat, vt, widen(curB));
    if (!splats[x->id])
      splats[x->id] = make(G, Op::VSplat, vt, widen(G));
    return splats[x->id];
  }
  // a compare's value is 0 or 1: the negated mask; the counter of a scalable
  // unit is VIota of the body's index; both made where first used
  RIVR_NOINLINE Inst* vec(Inst* x) override {
    if (!laneValue(x))
      return splat(x);
    if (isCmp(x->op) && !vmap[x->id])
      vmap[x->id] = mkV(curB, Op::Neg, masks[x->id]);
    if (x == iv && !vmap[x->id])
      vmap[x->id] = mkV(curB, Op::VIota, curIdx, curVl);
    return vmap[x->id];
  }
  Inst* splatK(Inst*& s, i64 v) { return splatKAt(G, s, v); }
  // m's array in block b: its base, with an index term base + (ix << log2
  // sz) computed once in G
  RIVR_NOINLINE Inst* arr(Block* b, const Mem& m) {
    if (!m.ix)
      return use(m.base, b);
    for (const Mem& d : derived)
      if (sameBase(d, m) && d.sz == m.sz)
        return d.op;
    Inst* _h0 = scaled(G, use(m.ix, G), m.sz);
    Inst* a = mkW(G, m.ineg ? Op::Sub : Op::Add, use(m.base, G), _h0);
    derived.push(Mem{a, m.base, 0, m.sz, m.ix, 1, false, m.ineg});
    return a;
  }
  // the address of m's element idx + off; in a body once per array
  RIVR_NOINLINE Inst* addr(Block* b, const Mem& m, Inst* idx, i64 off = 0) {
    if (m.st > 1 && idx)
      return saddr(b, m.base, m.st * m.sz, m.disp, idx, off);
    i64 disp = (i64)((u64)m.disp + (u64)(m.rev ? -off : off) * m.sz);
    if (!idx) {
      Inst* a = arr(b, m);
      return disp ? mkW(b, Op::Add, a, k(b, disp)) : a;
    }
    if (b != bodyB || idx != bodyIdx) {
      bodyB = b;
      bodyIdx = idx;
      for (Inst*& s : bodyScaled)
        s = nullptr;
      bodyAddr.clear();
    }
    for (const Mem& c : bodyAddr)
      if (same(c, m) && c.disp == disp && c.sz == m.sz)
        return c.op;
    Inst*& sc = bodyScaled[log2u(m.sz)];
    if (!sc)
      sc = scaled(b, idx, m.sz);
    Inst* a = mkW(b, m.rev ? Op::Sub : Op::Add, arr(b, m), sc);
    if (disp)
      a = mkW(b, Op::Add, a, k(b, disp));
    bodyAddr.push(Mem{a, m.base, disp, m.sz, m.ix, 1, m.rev, m.ineg});
    return a;
  }
  // The last iteration of a descending vector of vl lanes touches its lowest address.
  RIVR_NOINLINE Inst* vectorAddr(Block* b, const Mem& m, Inst* idx, i64 off, Inst* vl) {
    if (!m.rev || isC(vl))
      return addr(b, m, idx, m.rev ? off + vl->imm - 1 : off);
    if (!downIdx)
      downIdx = mkW(b, Op::Add, idx, vl);
    return addr(b, m, downIdx, off - 1);
  }
  const Mem* find(Inst* x) {
    for (const Mem& m : mem)
      if (m.op == x)
        return &m;
    fatal("internal: vectorizer access missing");
  }
  // base + (idx + off) * bytes + disp, elements of bytes bytes apart
  RIVR_NOINLINE Inst* saddr(Block* b, Inst* base, u32 bytes, i64 disp, Inst* idx, i64 off) {
    Inst* _h0 = make(b, Op::Mul, IT_W, idx, k(b, bytes));
    Inst* a = mkW(b, Op::Add, use(base, b), _h0);
    disp = (i64)((u64)disp + (u64)off * bytes);
    return disp ? mkW(b, Op::Add, a, k(b, disp)) : a;
  }
  // the bytes of cnt elements of m
  Inst* extent(Block* b, Inst* cnt, const Mem& m) { return m.st > 1 ? mkW(b, Op::Mul, cnt, k(b, m.st * m.sz)) : scaled(b, cnt, m.sz); }
  u32 memIdx(Inst* x) { return (u32)(find(x) - &mem[0]); }
  // where the vector body accesses mem[j]: a group's loads at its first
  // member, its stores at its last; merged stores at their last
  RIVR_NOINLINE u32 vpos(u32 j) {
    if (grp[j] == ~0u)
      return slast[j] != ~0u ? slast[j] : j;
    const Group& g = groups[grp[j]];
    return memIdx(g.store ? g.last : g.first);
  }
  // a difference of addresses modulo 2^ptrBits
  Inst* apart(Block* b, Inst* d) {
    if (M.ptrBits == M.wordBits)
      return d;
    Inst* z = mkW(b, Op::ZExt, d);
    z->imm = M.ptrBits;
    return z;
  }
  static i64 floorDiv(i64 a, i64 b) { return a >= 0 ? a / b : a / b - (a % b != 0); }
  // store s and access o of one array, both B bytes per iteration: o of
  // iteration i + d overlaps s of iteration i for d * B in (ds - do - szo,
  // ds - do + szs); vectors keep that order for d < 0 only with o first,
  // the body's order for d = 0, no order for d > 0 or of two stores
  RIVR_NOINLINE bool sameArray(u32 s, u32 o) {
    const Mem &q = mem[s], &p = mem[o];
    i64 B = (i64)(q.st * q.sz);
    if (B != (i64)(p.st * p.sz) || ((q.rev || p.rev) && q.st != p.st))
      return false;
    // Same-base rows cannot overlap if even the nearest displacement in
    // the target address space spans the entire range of iterations.
    if (q.st == 1 && p.st == 1 && (q.disp != p.disp || q.rev != p.rev)) {
      Range r = range(iv);
      auto low = [&](const Mem& m) { return (u64)m.disp + (m.rev ? -(u64)r.hi : (u64)r.lo) * m.sz; };
      i64 d = canonW((i64)(low(q) - low(p)), M.ptrBits);
      u64 gap = d < 0 ? -(u64)d : (u64)d;
      if (r.ok && (u64)r.hi - (u64)r.lo < gap / q.sz)
        return true;
      if (q.rev != p.rev)
        return false;
    }
    i64 d1, d2, diff1, diff2;
    if (__builtin_sub_overflow(q.disp, p.disp, &diff1) || __builtin_sub_overflow(diff1, (i64)p.sz, &d1) ||
        __builtin_sub_overflow(p.disp, q.disp, &diff2) || __builtin_sub_overflow(diff2, (i64)q.sz, &d2))
      return false;
    if (q.rev)
      std::swap(d1, d2);  // the distances of the mirrored addresses
    i64 q1 = floorDiv(d1, B), q2 = floorDiv(d2, B);
    if (q1 == INT64_MAX || q2 == INT64_MIN)
      return false;
    i64 lo = q1 + 1, hi = -q2 - 1;
    if (lo > hi)
      return true;
    bool before = vpos(o) < vpos(s);
    if (p.op->op == Op::Store)
      return lo == 0 && hi == 0 && !before;
    return hi <= 0 && (lo == 0 || before) && (hi < 0 || before == (o < s));
  }

  // store and access pairs: false if a dependence makes vectorizing wrong;
  // with emit, the runtime checks of overlaps and alignment
  RIVR_NOINLINE bool checks(bool emit, Vec<Inst*>& unsafe) {
    if (emit)
      noAliasPair = true;
    // extended indices that wrap around: the first or last one changes, or
    // more elements than they count
    for (const Wrap& w : wraps) {
      if (!emit) {
        nchecks++;
        continue;
      }
      Inst *first = use(i0, G), *one = k(G, 1);
      Inst* last = mkW(G, Op::Sub, use(n, G), one);
      Inst* _h0 = mkW(G, Op::Sub, last, first);
      unsafe.push(mkW(G, Op::LtU, k(G, (i64)((1ull << w.ext->imm) - 1)), _h0));
      for (Inst* x : {first, last}) {
        Inst* c = k(G, (i64)((u64)w.at.offset * (u64)(i64)w.sign));
        Inst* b = w.at.base ? use(w.at.base, G) : nullptr;
        if (b && w.sign < 0)
          b = mkW(G, Op::Neg, b);
        Inst* y = mkW(G, w.at.scale * w.sign < 0 ? Op::Sub : Op::Add, b ? mkW(G, Op::Add, b, c) : c, x);
        Inst* z = mkW(G, w.ext->op, y);
        z->imm = w.ext->imm;
        unsafe.push(mkW(G, Op::Ne, y, z));
      }
    }
    Inst* spans[ELEM_SIZES] = {};
    Vec<u32> vp;
    vp.resize(mem.n);
    for (u32 k = 0; k < mem.n; k++)
      vp[k] = vpos(k);
    auto once = [&](u32 a, u32 b) {
      if (grp[a] != ~0u || grp[b] != ~0u)
        return grp[a] == grp[b];
      return same(mem[a], mem[b]) && mem[a].disp == mem[b].disp && mem[a].sz == mem[b].sz;
    };
    auto sameStencil = [&](u32 a, u32 b) {
      return grp[a] == ~0u && grp[b] == ~0u && mem[a].st == 1 && mem[b].st == 1 &&
             same(mem[a], mem[b]) && mem[a].sz == mem[b].sz;
    };
    // One check per exact address/order key; probing replaces the earlier-access scan.
    struct SeenSet {
      struct Key {
        u64 base = 0;
        i64 disp = 0;
        u32 ix = 0, sz = 0, meta = 0;
        bool operator==(const Key& o) const { return base == o.base && disp == o.disp && ix == o.ix && sz == o.sz && meta == o.meta; }
      };
      Vec<Key> slots;
      u32 mask = 0;
      void reset(u32 n) {
        u32 cap = 1;
        while (cap < 4 * n)
          cap <<= 1;
        slots.assign(cap, Key{});
        mask = cap - 1;
      }
      static u32 at(const Key& k) {
        u64 h = k.base * 0x9e3779b97f4a7c15ull ^ (u64)k.disp * 0xbf58476d1ce4e5b9ull ^ k.ix * 0x517cc1b727220a95ull ^
                ((u64)k.sz << 32 | k.meta) * 0x94d049bb133111ebull;
        h ^= h >> 31;
        return (u32)h;
      }
      bool has(const Key& k) const {
        if (!k.base)
          return false;
        for (u32 i = at(k) & mask;; i = (i + 1) & mask) {
          const Key& x = slots[i];
          if (!x.base)
            return false;
          if (x == k)
            return true;
        }
      }
      void add(const Key& k) {
        if (!k.base)
          return;
        for (u32 i = at(k) & mask;; i = (i + 1) & mask) {
          Key& x = slots[i];
          if (x == k)
            return;
          if (!x.base) {
            x = k;
            return;
          }
        }
      }
    } seenSet;
    for (u32 s = 0; s < mem.n; s++) {
      if (mem[s].op->op != Op::Store)
        continue;
      u32 lo = s;
      for (u32 k = 0; k < s && slast[s] != ~0u && lo == s; k++)
        if (slast[k] == slast[s])
          lo = k;
      bool sSeen = false;
      for (u32 e = 0; e < s && !sSeen; e++)
        sSeen = mem[e].op->op == Op::Store && once(e, s);
      // the order of access a and store s in the vector body: 1 a after s, 2
      // a between the stores of a merged s (the scalar order of the path)
      u32 vps = vp[s];
      auto cls = [&](u32 a) -> u32 { return slast[s] != ~0u && a > lo && a < slast[s] ? 2 : vp[a] > vps; };
      seenSet.reset(mem.n);
      for (u32 o = 0; o < mem.n; o++) {
        const Mem &q = mem[s], &p = mem[o];
        bool st = p.op->op == Op::Store;
        u32 co = cls(o);
        auto key = [&](u32 a, bool stencil) {
          const Mem& m = mem[a];
          bool grouped = !stencil && grp[a] != ~0u;
          if (stencil && (grp[a] != ~0u || m.st != 1))
            return SeenSet::Key{};
          u32 flags = grouped ? 0u : (m.ineg ? 32u : 0u) | (m.rev ? 64u : 0u);
          return SeenSet::Key{grouped ? (u64)grp[a] + 1 : (u64)m.base->id + 1, grouped || stencil ? 0 : m.disp,
                              grouped || !m.ix ? 0u : m.ix->id + 1, grouped ? 0 : m.sz,
                              co | (st ? 4u : 0u) | (stencil ? 8u : grouped ? 16u
                                                                            : 0u) |
                                  flags};
        };
        SeenSet::Key onceKey = key(o, false), stencilKey = key(o, true);
        bool seen = seenSet.has(onceKey) || seenSet.has(stencilKey);
        if (o != s) {
          seenSet.add(onceKey);
          if (!st || o > s)
            seenSet.add(stencilKey);
        }
        if (o == s || (st && o < s))
          continue;
        // a store reaching another iteration's access of the same array
        if (sameBase(q, p)) {
          if (!sameArray(s, o))
            return false;
          continue;
        }
        if (sSeen || !mayAliasBase(M, q.base, p.base, !st))
          continue;
        // one check per pair of distinct arrays, a group's members as one;
        // same-base unit-stride stencil accesses coalesce into [pLo, pHi]
        if (seen)
          continue;
        if (!emit) {
          // more than any trip count that profitable() weighs pays for
          if (6 * (u64)++nchecks > FEW * ((vbytes() ? vbytes() : 16) / S) * (u64)(seq.n + 2))
            return false;
          continue;
        }
        Inst* _h1 = use(i0, G);
        Inst* cnt = mkW(G, Op::Sub, use(n, G), _h1);
        i64 pLo = p.disp, pHi = p.disp;
        if (grp[o] == ~0u && p.st == 1) {
          for (u32 e = o + 1; e < mem.n; e++)
            if (e != s && (mem[e].op->op == Op::Store) == st && cls(e) == cls(o) && sameStencil(e, o)) {
              if (mem[e].disp < pLo)
                pLo = mem[e].disp;
              if (mem[e].disp > pHi)
                pHi = mem[e].disp;
            }
        }
        i64 pExtra = pHi - pLo;
        if (st || q.rev || p.rev || q.sz != p.sz || q.st > 1 || p.st > 1 || cls(o) == 2 || (pExtra && cls(o))) {
          // two stores, elements of other sizes or strides (groups from their
          // start), or an order of the path: strict non-overlap of the byte
          // ranges from i0 on, qa < pa + ep and pa < qa + eq, as
          // qa - pa + eq - 1 <u eq + ep - 1
          Mem gq = q, gp = p;
          if (grp[s] != ~0u)
            gq.disp = groups[grp[s]].start;
          if (grp[o] != ~0u)
            gp.disp = groups[grp[o]].start;
          else
            gp.disp = pLo;
          auto low = [&](const Mem& m) { return m.rev ? addr(G, m, use(n, G), -1) : addr(G, m, use(i0, G)); };
          Inst *qa = low(gq), *pa = low(gp);
          Inst *eq = extent(G, cnt, q), *ep = extent(G, cnt, p);
          if (pExtra)
            ep = mkW(G, Op::Add, ep, k(G, pExtra));
          Inst* _h2 = make(G, Op::Sub, IT_W, eq, k(G, 1));
          Inst* d = mkW(G, Op::Add, make(G, Op::Sub, IT_W, qa, pa), _h2);
          Inst* _h3 = k(G, 1);
          Inst* _h4 = make(G, Op::Sub, IT_W, make(G, Op::Add, IT_W, eq, ep), _h3);
          unsafe.push(mkW(G, Op::LtU, apart(G, d), _h4));
          continue;
        }
        // unsafe if 0 < q - p < span, both ways for an access after the store
        // (it would read what a later element stored; allows qa == pa)
        if (cls(o))
          noAliasPair = false;
        Inst*& span = spans[log2u(q.sz)];
        if (!span) {
          Inst* _h5 = k(G, 1);
          span = mkW(G, Op::Sub, scaled(G, cnt, q.sz), _h5);
        }
        Mem gp = p;
        gp.disp = pLo;
        Inst* sp = pExtra ? mkW(G, Op::Add, span, k(G, pExtra)) : span;
        Inst *qa = addr(G, q, nullptr), *pa = addr(G, gp, nullptr);
        // The forward guard allows in-place and backward overlap. Repeating
        // lanes also needs the start of the load range outside the store range.
        if (repeatTail) {
          Block* b = cleanup ? cleanup : G;
          repeatTail = mkW(b, Op::And, repeatTail, mkW(b, Op::LtU, span, apart(b, mkW(b, Op::Sub, pa, qa))));
        }
        for (u32 dir = 0; dir < (cls(o) ? 2u : 1u); dir++) {
          Inst* d = apart(G, dir ? mkW(G, Op::Sub, pa, qa) : mkW(G, Op::Sub, qa, pa));
          unsafe.push(mkW(G, Op::LtU, make(G, Op::Sub, IT_W, d, k(G, 1)), sp));
        }
      }
    }
    // the counts of shifts, unless known below the lane width
    IdVec<u8> tested;
    for (Inst* x : seq) {
      if (role[x->id] != 1 || !shiftBy(x) || countFits(x))
        continue;
      Inst* c = x->args[1];
      if (!tested.n)
        tested.resize(f->nextId);
      if (tested[c->id])
        continue;
      tested[c->id] = 1;
      if (emit) {
        Inst* _h0 = use(c, G);
        unsafe.push(mkW(G, Op::LeU, k(G, 8 * S), _h0));
      } else
        nchecks++;
    }
    // the first vector of every array aligned; full vectors keep it so. With equal steps,
    // arrays congruent modulo align (Larsen, Witchel and Amarasinghe, PACT 2002) peel to it;
    // two checked accesses of one array apart by no multiple of it never pass
    auto permuted = [&](u32 j) { return U.realign && grp[j] != ~0u && groups[grp[j]].perm; };
    auto checked = [&](u32 j) { return !permuted(j) && (grp[j] == ~0u || mem[j].disp == groups[grp[j]].start) && !(ralFree && realignable(j)); };
    for (u32 j = 0; U.align && !U.alignOpt && j < mem.n; j++)
      for (u32 k = 0; k < j; k++)
        if (checked(j) && checked(k) && same(mem[j], mem[k]) && mem[j].st == mem[k].st &&
            ((u64)mem[j].disp - (u64)mem[k].disp) % U.align)
          return false;
    if (reverse && U.alignOpt)
      unal = true;
    if (!emit || !U.align || reverse)
      return true;
    // equal steps among the accesses that stay aligned (realigned loads need not)
    Vec<u32> al;
    u32 lead = ~0u;
    bool even = true;
    for (u32 j = 0; j < mem.n; j++)
      if (!permuted(j) && (grp[j] == ~0u || mem[j].disp == groups[grp[j]].start))
        al.push(j);
    for (u32 pass = 0; pass < 2 && lead == ~0u; pass++)
      for (u32 j : al)
        if (pass || checked(j)) {
          lead = lead == ~0u ? j : lead;
          even &= mem[j].st * mem[j].sz == mem[lead].st * mem[lead].sz;
        }
    // alignOpt (CPU model): peeled only where an access gains, else unaligned
    unal = false;
    bool gain = !U.alignOpt;
    for (u32 j : al)
      gain |= aligned(mem[j]) != 0;
    // no peel where the trip count leaves no vector step after the longest one
    peel = al.n && even && gain && U.bytes && !fewTrips(2 * (i64)(vbytes() / S) - 1) ? lead : ~0u;
    // realignment: a store peeled where there is one, the loads' checks last
    for (u32 j : al)
      if (U.realign && peel != ~0u && mem[j].op->op == Op::Store && mem[peel].op->op != Op::Store)
        peel = j;
    nov = unsafe.n;
    if (ralAll)
      peel = ~0u;
    unal = peel == ~0u && U.alignOpt;
    ldChk.clear();
    nld = unsafe.n;
    if (unal || ralAll)
      return true;
    for (u32 pass = 0; pass < 2; pass++) {
      nld = unsafe.n;
      for (u32 j : al) {
        if (realignable(j) != (pass == 1))
          continue;
        Inst* a = addr(G, mem[j], use(i0, G));
        if (peel != ~0u && j == peel)
          continue;
        if (pass)
          ldChk.push(j);
        // another step than the peeled access: congruent only after the peel
        if (peel != ~0u && mem[j].st * mem[j].sz != mem[peel].st * mem[peel].sz) {
          unsafe.push(k(G, 1));
          continue;
        }
        if (peel != ~0u)
          a = mkW(G, Op::Sub, a, addr(G, mem[peel], use(i0, G)));
        Inst* _h6 = k(G, 0);
        unsafe.push(mkW(G, Op::Ne, make(G, Op::And, IT_W, a, k(G, U.align - 1)), _h6));
      }
    }
    return true;
  }

  // whether the code for x reads p and q, operands of what it takes in, instead of its own
  RIVR_NOINLINE bool folded(Inst* x, Inst*& p, Inst*& q) {
    if (role[x->id] == 5) {
      if (x->op != Op::Add)
        return false;
      if (reds[chain[x->id]].prod)
        return prodTerm(redX(x), p, q);
      Inst* t = redX(x);
      while (isExt(t))
        t = t->args[0];
      return dotDead.n && dotDead[t->id] && absDiff(t, p, q);
    }
    if (role[x->id] != 1)
      return false;
    if (Inst* s = avgSum(x)) {
      p = s->args[0];
      q = s->args[1];
      return true;
    }
    if (LaneMulHigh h; highShift(x, h)) {
      p = h.a;
      q = h.b;
      return true;
    }
    return diffOfOperands(x) && absDiff(x, p, q);
  }
  // lane values a * iv + b (a constant, b invariant), of the
  // counter by sums, differences, negations, constant products, left shifts
  // and extensions that are the lanes; those with other users become vector
  // induction variables stepped by a * lanes (strength reduction, Allen,
  // Cocke and Kennedy, "Reduction of operator strength", 1981)
  RIVR_NOINLINE void affine() {
    aff.assign(f->nextId, 0);
    coef.resize(f->nextId);
    inds.clear();
    wholeAff.clear();
    if (!ivLane)
      return;
    aff[iv->id] = 1;
    coef[iv->id] = 1;
    // the coefficient of operand k, 0 for an invariant one
    auto term = [&](Inst* x, u32 k, u64& c) {
      Inst* y = x->args[k];
      c = laneValue(y) && aff[y->id] ? (u64)coef[y->id] : 0;
      return !laneValue(y) || aff[y->id];
    };
    for (Inst* x : seq) {
      if (x->dead || !laneValue(x) || x->op == Op::Load || anyCmp(x->op))
        continue;
      u64 a = 0, b = 0;
      bool ok = term(x, 0, a);
      switch (x->op) {
      case Op::Add:
        ok &= term(x, 1, b);
        a += b;
        break;
      case Op::Sub:
        ok &= term(x, 1, b);
        a -= b;
        break;
      case Op::Neg:
      case Op::Not: a = 0 - a; break;
      case Op::Mul:
      case Op::Shl: {
        Inst* inner;
        i64 fac;
        ok = constScale(x, inner, fac, 64, true) && term(x, inner == x->args[0] ? 0 : 1, a);
        if (ok)
          a *= (u64)fac;
        break;
      }
      case Op::SExt:
      case Op::ZExt: ok &= extIsLane(x); break;
      default: ok = false;
      }
      if (!ok || !a)
        continue;
      aff[x->id] = 1;
      coef[x->id] = (i64)a;
    }
    // the affine values that other lane values, stores or reductions use
    auto uses = [&](Inst* y) {
      if (laneValue(y) && aff[y->id] == 1) {
        aff[y->id] = 2;
        inds.push(Ind{y, nullptr, nullptr});
      }
    };
    for (Inst* x : seq) {
      if (x->dead || dbg(x) || (laneValue(x) && aff[x->id]) ||
          !(role[x->id] == 1 || role[x->id] == 5 || x->op == Op::Store || x->op == Op::CondBr || x->op == Op::Switch))
        continue;
      Inst *p, *q;
      if (folded(x, p, q)) {
        uses(p);
        uses(q);
      } else
        for (Inst* y : x->args)
          uses(y);
    }
    if (!U.bytes) {
      std::swap(aff, wholeAff);
      aff.assign(f->nextId, 0);
    }
  }

  // the leaves of the sum x of lane values used only in it
  RIVR_NOINLINE void addends(Inst* x, bool root, Vec<Inst*>& out, Vec<Inst*>* sums) {
    if (x->op != Op::Add || !laneValue(x) || role[x->id] != 1 || aff[x->id] || (dotDead.n && dotDead[x->id]) ||
        (!root && irRealUsers(x) != 1)) {
      out.push(x);
      return;
    }
    if (sums)
      sums->push(x);
    for (Inst* a : x->args)
      addends(a, false, out, sums);
  }
  // x = y * c of a signed 16-bit load y and an invariant c that fits 16 bits
  RIVR_NOINLINE bool product16(Inst* x, bool root, Inst*& y, Inst*& c) {
    if (x->op != Op::Mul || !laneValue(x) || role[x->id] != 1 || mulShift(x) >= 0 || (!root && irRealUsers(x) != 1))
      return false;
    bool sw = laneValue(x->args[1]);
    y = x->args[sw];
    c = x->args[!sw];
    return y->op == Op::Load && y->sign && y->size == 2 && laneValue(y) && !laneValue(c) && fits(range(c), 16, true);
  }
  // sums of such products in 32-bit lanes, two by each VDotB (x86's pmaddwd)
  RIVR_NOINLINE void pairSums() {
    pairs.assign(f->nextId, 0);
    if (!U.bytes || S != 4 || isVecFloat(lane) || !(caps() & VC_DOTB))
      return;
    Vec<Inst*> out, sums;
    Inst *y, *c;
    for (u32 j = seq.n; j-- > 0;) {
      Inst* x = seq[j];
      if (pairs[x->id] || (x->op != Op::Add && x->op != Op::Mul))
        continue;
      out.clear();
      sums.clear();
      addends(x, true, out, &sums);
      u32 n = 0;
      for (Inst* m : out)
        if (product16(m, m == x, y, c)) {
          pairs[m->id] = PAIR_IN;
          n++;
        }
      if (!n)
        continue;
      for (Inst* s : sums)
        pairs[s->id] = PAIR_IN;
      pairs[x->id] = PAIR_SUM;
    }
    // of loads only in products the low halves count
    for (const Mem& m : mem) {
      bool all = m.op->op == Op::Load && m.op->sign && m.sz == 2;
      for (Inst* u : m.op->users)
        all &= dbg(u) || (u->op == Op::Mul && pairs[u->id]);
      if (all)
        pairs[m.op->id] = PAIR_LOW;
    }
  }
  RIVR_NOINLINE Inst* pairSum(Block* b, Inst* x) {
    Vec<Inst*> out;
    addends(x, true, out, nullptr);
    Inst *sum = nullptr, *first = nullptr, *y0 = nullptr, *c0 = nullptr, *y, *c;
    auto add = [&](Inst* v) { sum = sum ? make(b, Op::Add, lane, sum, v) : v; };
    auto dot = [&](Inst* y1, Inst* c1) {
      Inst*& cv = splats[first->id];
      if (!cv) {
        Inst* _h0 = k(G, 0xffff);
        Inst* w = mkW(G, Op::And, use(c0, G), _h0);
        if (c1) {
          Inst* _h1 = k(G, 16);
          w = mkW(G, Op::Or, w, mkW(G, Op::Shl, use(c1, G), _h1));
        }
        cv = make(G, Op::VSplat, lane, w);
      }
      Inst* _h2 = y1 ? vec(y1) : nullptr;
      Inst* d = y1 ? make(b, Op::VDotB, lane, vec(y0), _h2, cv) : make(b, Op::VDotB, lane, vec(y0), cv);
      d->imm = y1 ? 2 : 1;
      add(d);
      first = nullptr;
    };
    for (Inst* m : out) {
      if (!product16(m, m == x, y, c)) {
        add(vec(m));
      } else if (first) {
        dot(y, c);
      } else {
        first = m;
        y0 = y;
        c0 = c;
      }
    }
    if (first)
      dot(nullptr, nullptr);
    return sum;
  }

  RIVR_NOINLINE bool feasible() {
    Vec<Inst*> none;
    nchecks = 0;
    if (!checks(false, none))
      return false;
    permTail();
    // vector registers: the peak of lane values live in the body, the splats
    // live throughout, two for temporaries of the selected instructions;
    // groups load their fields at the first member (packed structures live
    // to the last), store them at the last
    // positions without the debug markers: -g must not change the estimate
    Vec<Inst*> sq;
    Vec<u32> bs;
    for (u32 r = 0; r + 1 < bstart.n; r++) {
      bs.push(sq.n);
      for (u32 j = bstart[r]; j < bstart[r + 1]; j++)
        if (seq[j]->op != Op::DbgValue)
          sq.push(seq[j]);
    }
    bs.push(sq.n);
    u32 nb = sq.n;
    IdVec<u32> last, at;
    Vec<u32> born, dies, liveAt;
    last.assign(f->nextId, ~0u);
    at.resize(f->nextId);
    for (u32 j = 0; j < nb; j++)
      at[sq[j]->id] = j;
    born.resize(nb + 1);
    dies.resize(nb + 2);
    liveAt.resize(nb);
    auto span = [&](u32 a, u32 b, u32 n = 1) {
      born[a] += n;
      dies[b <= a ? a + 1 : b] += n;
    };
    IdVec<u32> inv;  // uses of invariant operands
    Vec<Inst*> invs;
    inv.resize(f->nextId);
    u32 splatsNeeded = 0, peak = 0, live = 0;
    bool anySad = false, ops = false;  // fused VAccW nodes; other lane operations
    bool zero = false;                 // conditions of values: their compare with 0
    affine();
    narrowTrees();
    pairSums();
    // chain nodes of reductions are lane values (what their paths add)
    auto lv = [&](Inst* y) { return laneValue(y) || (inLoop(y) && role[y->id] == 5); };
    auto later = [](u32 a, u32 b) { return a == ~0u || (b != ~0u && b > a) ? b : a; };
    for (u32 j = 0; j < nb; j++) {
      Inst* x = sq[j];
      bool br = x->op == Op::CondBr || x->op == Op::Switch;
      if (!(role[x->id] == 1 || role[x->id] == 5 || x->op == Op::Store || br) || aff[x->id] ||
          (role[x->id] == 5 && reds[chain[x->id]].dep != ~0u))
        continue;
      // a fused VAccW's consumed nodes hold no vectors: their inputs live to it
      bool sad = dotDead.n && dotDead[x->id] == 2;
      anySad |= sad;
      ops |= role[x->id] == 1 && !sad && !(isExt(x) && extIsLane(x));
      if (!sad && ((x->op == Op::ZExt && !extIsLane(x)) || (x->op == Op::UAddSat && x->imm < 8 * S)))
        splatsNeeded++;
      if (!sad && x->op == Op::Abs && vecOp(M, Op::Abs, vty(x)) > 3)
        zero = true;
      Inst* c = !sad && (x->op == Op::CondBr || x->op == Op::Select) ? x->args[0] : nullptr;
      if (c && !(anyCmp(c->op) && laneValue(c)))
        zero = true;
      bool count = wordCount(x) || x->op == Op::SExt || x->op == Op::ZExt || x->op == Op::CondBr;
      u32 first = x->op == Op::Store ? 1 : 0, end = count ? 1 : x->args.n, p = j;
      if (x->op == Op::Store && grp[memIdx(x)] != ~0u)
        p = at[groups[grp[memIdx(x)]].last->id];
      Inst* deep[2] = {};
      bool fold = U.noSpill && folded(x, deep[0], deep[1]);
      for (u32 k = 0; k < 2 && fold; k++)
        if (lv(deep[k]))
          last[deep[k]->id] = later(last[deep[k]->id], j);
      for (u32 a = first; a < end; a++) {
        Inst* y = x->args[a];
        if ((mulShift(x) >= 0 && y->op == Op::Const) || role[y->id] == 4 || (dotDead.n && dotDead[y->id] == 2))
          continue;
        if (lv(y))
          last[y->id] = later(last[y->id], fold && role[y->id] != 5 ? at[y->id] : p);
        else if (!inv[y->id]++) {
          invs.push(y);
          splatsNeeded++;
        }
      }
    }
    splatsNeeded += zero;
    // fixed width: the induction variables and their steps throughout;
    // scalable: the counter's lanes and the step's 1
    u32 steps = 0;
    if (U.bytes) {
      live = inds.n;
      for (u32 j = 0; j < inds.n; j++) {
        bool seen = false;
        for (u32 e = 0; e < j; e++)
          seen |= coef[inds[e].x->id] == coef[inds[j].x->id];
        steps += !seen;
      }
      splatsNeeded += steps;
    } else if (ivLane) {
      live = 1;
      if (stepLane && !inv[step->args[1]->id]) {
        inv[step->args[1]->id] = 1;
        splatsNeeded++;
      }
    }
    for (const Red& r : reds)
      last[r.root->id] = at[r.root->id];
    // chain extensions and first operations r op x are the vector of their
    // operand (x): it lives as long as they do
    IdVec<u8> alias;
    alias.resize(f->nextId);
    for (u32 j = nb; j-- > 0;) {
      Inst* x = sq[j];
      if (role[x->id] != 5 || reds[chain[x->id]].dep != ~0u || x->op == Op::Phi || x->op == Op::Select)
        continue;
      Inst* a = isExt(x) ? x->args[0] : role[x->args[0]->id] == 4 || role[x->args[1]->id] == 4 ? redX(x)
                                                                                               : nullptr;
      if (!a || !lv(a))
        continue;
      last[a->id] = later(last[a->id], last[x->id]);
      alias[x->id] = 1;
    }
    // dot products: their terms and sums are no vectors, sums of lanes take
    // a splat of 1
    bool ones = false;
    for (u32 j = 0; j < nb; j++) {
      Inst* x = sq[j];
      if (dotOnly() && role[x->id] == 5 && redX(x)->op != Op::FMul)
        ones = true;
      if (!lv(x) || role[x->id] == 2 || aff[x->id] || alias[x->id] || (role[x->id] == 5 && reds[chain[x->id]].dep != ~0u) ||
          (dotOnly() && (x->op == Op::FMul || role[x->id] == 5)))
        continue;
      u32 g = x->op == Op::Load ? grp[memIdx(x)] : ~0u;
      if (g != ~0u && !groups[g].seg && onlyCopied(x))
        continue;
      span(g != ~0u && groups[g].seg ? at[groups[g].first->id] : j, last[x->id] == ~0u ? nb : last[x->id]);
    }
    // permuted groups: the sources of loads to the last member, the controls throughout
    for (u32 gi = 0; gi < groups.n; gi++) {
      const Group& g = groups[gi];
      if (g.dotb) {
        splatsNeeded += g.dotBias ? 2 : 1;
      } else if (g.perm && !g.store) {
        span(at[g.first->id], lastUse(gi, at), pieces(g));
      } else if (g.copy && !g.perm) {
        Vec<Move> ms;
        u64 konst = 0;
        if (g.store)
          moves(g, ms, konst);
        else
          span(at[g.first->id], lastUse(gi, at), g.st * g.sz / S);
        for (const Move& m : ms)
          splatsNeeded += !shiftOnly(m, 8 * g.st * g.sz);
        splatsNeeded += konst != 0;
      } else if (g.zip) {
        splatsNeeded += g.sz < S;
        if (!g.store)
          span(at[g.first->id], at[g.last->id], g.st);
      } else if (!g.seg && !g.perm) {
        if (g.sz < S || g.store)
          splatsNeeded++;
        if (!g.store)
          span(at[g.first->id], at[g.last->id], packedNarrow(g) ? g.st * g.sz / S : 1);
      }
    }
    // in registers unless the unit reads them from memory
    u32 nctl = permCtls();
    splatsNeeded += U.permMem ? 0 : nctl;
    // masks from their making to their last user: the mask of p's edge to s
    // the OR of a masked s and the selects of s's phis (but by the last edge)
    auto user = [&](Block* p, Block* s) {
      if (s == H)
        return ~0u;
      u32 r = ri[s->id], u = every[r] ? ~0u : bs[r];
      bool sel = false;
      for (u32 k = 0; k + 1 < s->preds.n; k++)
        sel |= s->preds[k] == p;
      for (u32 j = bs[r]; sel && j < bs[r + 1] && sq[j]->op == Op::Phi; j++)
        u = j;
      return u;
    };
    for (u32 r = 0; r < R.n; r++) {
      Inst* t = R[r]->term();
      u32 end = bs[r + 1] - 1;
      // a block's: by its branch, merged stores and its unconditional edge
      if (!every[r]) {
        u32 me = t->op != Op::Br ? end : user(R[r], t->tgt[0]);
        for (u32 j = 0; j < mem.n; j++)
          if (slast[j] != ~0u && mem[j].op->bb == R[r])
            me = later(me, at[mem[j].op->id]);
        if (me != ~0u)
          span(bs[r], me);
      }
      for (u32 k = 0; k < R[r]->succs.n && t->op != Op::Br; k++)
        if (user(R[r], R[r]->succs[k]) != ~0u)
          span(end, user(R[r], R[r]->succs[k]));
    }
    for (u32 j = 0; j < mem.n; j++) {
      bool head = slast[j] != ~0u;
      for (u32 k = 0; k < j && head; k++)
        head = slast[k] != slast[j];
      if (head)
        span(at[mem[j].op->id], at[mem[slast[j]].op->id]);
    }
    for (u32 j = 0; j < nb; j++) {
      u32 before = live;
      live -= dies[j];
      live += born[j];
      liveAt[j] = live > before ? live : before;
      if (live > peak)
        peak = live;
    }
    // flushed sums: their zero lanes
    nsplats = splatsNeeded;
    // two for temporaries, an accumulator per reduction; units of dot
    // products only take the operands that die at VDot, accumulators are scalars
    // no temporaries where every lane operation is a fused VAccW's
    u32 temps = anySad && !ops ? 0 : 2;
    u32 need = dotOnly() ? peak + splatsNeeded + ones : peak + splatsNeeded + temps + reds.n + (flushAt ? 1 : 0);
    // realignment: per stream its control, unpacked ones their whole vector,
    // as many as fit their carried vector (Stream)
    u32 ns = 0, nwhole = 0;
    for (u32 j = 0; j < mem.n; j++) {
      bool first = realignable(j);
      for (u32 e = 0; e < j && first; e++)
        first = !realignable(e) || !sameAt(streamOf(e), streamOf(j));
      ns += first;
      nwhole += first && parts(j) > 1;
    }
    if (!U.bytes && need + inds.n > U.regs)
      inds.clear();
    // controls in registers first (each saves its step a VAlignCtl), those
    // that do not fit from each step's address (one load unit operation, as
    // the reload of a spilled one; a temporary), then carried vectors
    u32 avail = need + nwhole < U.regs ? U.regs - need - nwhole : 0;
    ralCtl = avail >= ns ? ns : avail ? avail - 1
                                      : 0;
    ralOk = ns && avail;
    // ralSad: loads that all realign need no peel, checks or versions
    ralAll = U.ralSad && ralOk;
    for (u32 j = 0; ralAll && j < mem.n; j++)
      ralAll = realignable(j);
    if (ralOk) {
      u32 rest = avail - ralCtl - (ralCtl < ns);
      ncarry = rest < ns ? rest : ns;
      need += nwhole + ralCtl + (ralCtl < ns) + ncarry;
    } else if (ns) {
      // the loads then need congruence
      ralFree = false;
      if (!checks(false, none))
        return false;
    }
    // interleaving c of the four copies: c - 1 more accumulators per
    // reduction and splats per step; of the inductions c copies live below
    // four, at four the first one through the body (the next step's base)
    for (inter = U.bytes && !hasDep() ? 4 : (!U.bytes && U.exact && !hasDep() && !flushAt ? 2 : 1); inter > 1; inter /= 2)
      if (need + (inter - 1) * reds.n + steps * (inter - 1 + (inter < 4 ? inter - 1 : 1)) <= U.regs)
        break;
    // wider accumulators whose lanes the unit cannot add: one, not combined copies
    for (const Red& r : reds)
      if (r.accTy && !(U.caps[r.accTy - IT_V8] & VC_ADD))
        inter = 1;
    if (need <= U.regs) {
      regNeed = need;
      return true;
    }
    noRegs = flane == IT_V8;
    // vector values do not spill: splats of the invariants used least are
    // made again at each use (rematerialized), a register only there
    if (!U.splatLocal || !invs.n)
      return false;
    msort(invs, [&](Inst* a, Inst* b) { return inv[a->id] < inv[b->id]; });
    remat.resize(f->nextId);
    u32 base = need - peak;
    for (Inst* y : invs) {
      u32 newPeak = peak;
      for (u32 j = 0; j < nb; j++) {
        Inst* x = sq[j];
        bool br = x->op == Op::CondBr || x->op == Op::Switch;
        if (!(role[x->id] == 1 || role[x->id] == 5 || x->op == Op::Store || br) || aff[x->id] ||
            (role[x->id] == 5 && reds[chain[x->id]].dep != ~0u))
          continue;
        bool count = wordCount(x) || x->op == Op::SExt || x->op == Op::ZExt || x->op == Op::CondBr;
        u32 first = x->op == Op::Store ? 1 : 0, end = count ? 1 : x->args.n;
        bool used = false;
        for (u32 a = first; a < end; a++)
          if (x->args[a] == y && !(mulShift(x) >= 0 && y->op == Op::Const) && role[y->id] != 4)
            used = true;
        if (used && ++liveAt[j] > newPeak)
          newPeak = liveAt[j];
      }
      remat[y->id] = 1;
      peak = newPeak;
      base--;
      if (base + peak <= U.regs) {
        regNeed = base + peak;
        return true;
      }
    }
    return false;
  }

  // the vector form of lane operation x in block b
  RIVR_NOINLINE Inst* laneInst(Block* b, Inst* x) {
    if (x->op == Op::FConv)
      return vec(x->args[0]);
    bool count = wordCount(x);
    i32 sh = mulShift(x);
    u8 t = vty(x);
    if (sh >= 0) {
      Inst* y = x->args[x->args[0]->op == Op::Const && x->args[0]->imm == (1ll << sh) ? 1 : 0];
      if (!sh)
        return vec(y);
      Inst* by = k(b, sh);
      return make(b, Op::Shl, t, vec(y), by);
    }
    if (x->op == Op::ShrL || x->op == Op::ShrA)
      if (Inst* sum = avgSum(x)) {
        Inst* _h0 = vec(sum->args[1]);
        return make(b, Op::UAvg, t, vec(sum->args[0]), _h0);
      }
    if (LaneDiv v; x->op >= Op::DivS && x->op <= Op::RemU && divLanes(x, v))
      return divInst(b, x, v);
    if (LaneMulHigh h; highShift(x, h))
      return mulHighInst(b, x, h);
    Inst* a = vec(x->args[0]);
    if (x->op == Op::Bswap)
      return swap(b, x, a, t, S);
    // (v + (v >> k)) >> (16 - k) = high16(v * (2^k + 1)).
    // laneOp proved both logical shifts exact at this width.
    if ((U.mulhi & 2) && t == IT_V16 && x->op == Op::ShrL && x->args[0]->op == Op::Add && a->op == Op::Add && x->args[1]->imm) {
      u32 k = 16 - (u32)x->args[1]->imm;
      for (u32 j = 0; j < 2; j++) {
        Inst *v = a->args[j], *r = a->args[1 - j];
        if (r->op == Op::ShrL && r->args[0] == v && isC(r->args[1]) && r->args[1]->imm == k)
          return make(b, Op::MulHU, t, v, splatK(splats[x->id], (1u << k) + 1));
      }
    }
    // A NaN converted to a signed 64-bit word has zero low bits on these units.
    if (x->op == Op::FToI && M.wordBits > 8 * S && x->size != 4)
      a = mkV(b, Op::And, make(b, Op::FEq, lane, a, a), a);
    if (x->op == Op::UAddSat && x->imm < 8 * S) {
      Inst* s = make(b, Op::Add, t, a, vec(x->args[1]));
      Inst*& m = splats[x->id];
      if (!m)
        m = make(G, Op::VSplat, t, k(G, (i64)((1ull << x->imm) - 1)));
      return make(b, U.caps[t - IT_V8] & VC_UMIN ? Op::UMin : Op::SMin, t, s, m);
    }
    if (x->op == Op::Abs)
      return diffOfOperands(x) ? absDiffInst(b, x) : make(b, Op::Abs, t, a);
    if (f16Max && x->op == Op::FMax)
      return make(b, Op::SMax, t, a, vec(x->args[1]));
    if (x->op == Op::SMin || x->op == Op::SMax || x->op == Op::UMin || x->op == Op::UMax)
      return make(b, extreme(x), t, a, vec(x->args[1]));
    Inst* c = x->args.n < 2 ? nullptr : count ? use(x->args[1], b)
                                              : vec(x->args[1]);
    Inst* v = make(b, x->op, t, a, c);
    v->imm = x->imm;
    if (x->op == Op::IToF || x->op == Op::FToI)
      v->sign = x->sign;
    // 32-bit lane product where one operand fits in u15 and the other in s16
    if (x->op == Op::Mul && t == IT_V32) {
      Range r0 = range(x->args[0]), r1 = range(x->args[1]);
      if ((fits(r0, 15, false) && fits(r1, 16, true)) || (fits(r1, 15, false) && fits(r0, 16, true)))
        v->aux |= 1;
    }
    return v;
  }

  // an extension narrower than the lanes: the low imm bits masked, or
  // shifted up and arithmetically back
  RIVR_NOINLINE Inst* ext(Block* b, Inst* x) {
    Inst* a = vec(x->args[0]);
    if (extIsLane(x))
      return a;
    u32 from = (u32)x->imm, up = 8 * S - from;
    u8 t = vty(x);
    if (x->op == Op::ZExt) {
      Inst*& m = splats[x->id];
      if (!m)
        m = make(G, Op::VSplat, t, k(G, (i64)((1ull << from) - 1)));
      return make(b, Op::And, t, a, m);
    }
    Inst* _h0 = k(b, up);
    return make(b, Op::ShrA, t, make(b, Op::Shl, t, a, k(b, up)), _h0);
  }

  // the lane mask of compare x: a < b signed; constant bounds of <= folded to
  // <; unsigned against the sign bit as signed against 0/-1; other unsigned
  // with the sign bits flipped unless both fit below them
  RIVR_NOINLINE Inst* cmpMask(Block* b, Inst* x) {
    Inst *a = x->args[0], *c = x->args[1];
    if (mixed && !isFCmp(x->op)) {
      Inst* _h0 = k(b, 8 * S - 1);
      return make(b, Op::ShrA, vty(x), vec(a), _h0);
    }
    // floats: a != b (true unordered) as not a == b (ordered)
    if (isFCmp(x->op)) {
      Inst *p = vec(a), *q = vec(c);
      if (f16Max)
        return mkV(b, Op::LtS, p, q);
      Inst* m = mkV(b, x->op == Op::FNe ? Op::FEq : x->op, p, q);
      return x->op == Op::FNe ? mkV(b, Op::Not, m) : m;
    }
    return emitIntCmpMask(b, G, x, true);
  }
  // the lane mask of condition c: a compare's, or a value's nonzero lanes
  RIVR_NOINLINE Inst* condMask(Block* b, Inst* c) {
    if (anyCmp(c->op) && laneValue(c))
      return masks[c->id];
    Inst* _h0 = splatK(zeroSplat, 0);
    return mkV(b, Op::Not, make(b, Op::Eq, lane, vec(c), _h0));
  }
  // t where mask m is set, else e (or the vector ev): e ^ ((t ^ e) & m), an
  // and when one side is 0, the mask itself for all ones and 0, -e as (e ^ m)
  // - m; in t's lanes, which in mixed loops are not the mask's
  RIVR_NOINLINE Inst* blend(Block* b, Inst* m, Inst* t, Inst* e, Inst* ev = nullptr) {
    u64 ones = lowMask(8 * S);
    u8 ty = vty(t);
    // p < q ? p : q is FMin(p, q), p < q ? q : p FMax(q, p) (their definitions)
    bool neg = m->op == Op::Not && m->bb == b;
    Inst* c = neg ? m->args[0] : m;
    if (f16Max && c->op == Op::LtS && (caps() & VC_SMIN)) {
      Inst *tv = vec(t), *fv = ev ? ev : vec(e);
      if (neg)
        std::swap(tv, fv);
      if (tv == c->args[1] && fv == c->args[0])
        return mkV(b, Op::SMax, tv, fv);
    }
    if (c->op == Op::FLt && (caps() & VC_FMIN) && M.minMax) {
      Inst *tv = vec(t), *fv = ev ? ev : vec(e);
      if (neg)
        std::swap(tv, fv);
      if ((tv == c->args[0] && fv == c->args[1]) || (tv == c->args[1] && fv == c->args[0]))
        return mkV(b, tv == c->args[0] ? Op::FMin : Op::FMax, tv, fv);
    }
    if (!ev && e->op == Op::Const && e->imm == 0) {
      if (t->op == Op::Const && ((u64)t->imm & ones) == ones && m->ty == ty)
        return m;
      return make(b, Op::And, ty, m, vec(t));
    }
    if (t->op == Op::Const && t->imm == 0) {
      Inst* _h0 = ev ? ev : vec(e);
      return make(b, Op::And, ty, notMask(b, m), _h0);
    }
    if (!neg && !ev && t->op == Op::Neg && t->args[0] == e)
      return make(b, Op::Sub, ty, make(b, Op::Xor, ty, vec(e), m), m);
    Inst* tv = vec(t);
    if (!ev)
      ev = vec(e);
    // by a negated mask: e where it is clear
    if (m->op == Op::Not && m->bb == b) {
      m = m->args[0];
      std::swap(tv, ev);
    }
    return make(b, Op::Xor, ty, ev, make(b, Op::And, ty, make(b, Op::Xor, ty, tv, ev), m));
  }
  RIVR_NOINLINE Inst* select(Block* b, Inst* x) {
    if (absDiffOp(x))
      return absDiffInst(b, x);
    Inst* m = condMask(b, x->args[0]);
    return mixed && !isFCmp(x->args[0]->op) ? make(b, Op::Add, vty(x), vec(x->args[2]), m) : blend(b, m, x->args[1], x->args[2]);
  }

  // the mask of the edges from p to s in the body being emitted
  RIVR_NOINLINE Inst* edgeMask(Block* p, Block* s) {
    u32 k = 0;
    while (p->succs[k] != s)
      k++;
    return emask[eoff[ri[p->id]] + k];
  }
  // the masks of block r's edges by successor: m(k) of each, ORed where
  // successors repeat (a switch's cases of one target)
  template <class F>
  void edges(Block* b, u32 r, F m) {
    Block* p = R[r];
    for (u32 k = 0; k < p->succs.n; k++) {
      Inst* e = m(k);
      u32 j = 0;
      while (p->succs[j] != p->succs[k])
        j++;
      emask[eoff[r] + k] = e;
      if (j < k)
        emask[eoff[r] + j] = mkV(b, Op::Or, emask[eoff[r] + j], e);
    }
  }
  // phi operand k comes by an edge that a later operand repeats
  static bool repeated(Inst* x, u32 k) {
    for (u32 j = k + 1; j < x->args.n; j++)
      if (x->bb->preds[j] == x->bb->preds[k])
        return true;
    return false;
  }
  // a join's phi: its operands chosen by the masks of their edges
  RIVR_NOINLINE Inst* phiSel(Block* b, Inst* x) {
    u32 n = x->args.n;
    Inst* v = nullptr;
    for (u32 k = n - 1; k-- > 0;)
      if (!repeated(x, k))
        v = blend(b, edgeMask(x->bb->preds[k], x->bb), x->args[k], v ? nullptr : x->args[n - 1], v);
    return v ? v : vec(x->args[n - 1]);
  }
  // the sum of the lanes of term t (a product: of its operands' lanes)
  RIVR_NOINLINE Inst* dot(Block* b, Inst* t) {
    if (t->op == Op::FMul && role[t->id] == 1) {
      Inst* _h0 = vec(t->args[1]);
      return make(b, Op::VDot, t->ty, vec(t->args[0]), _h0);
    }
    if (!oneSplat) {
      Inst* one = make(G, Op::Const, t->ty);
      one->imm = encodeFloat(t->ty, 1.0);
      oneSplat = mkV(G, Op::VSplat, one);
    }
    return make(b, Op::VDot, t->ty, vec(t), oneSplat);
  }
  // a reduction's chain node: what the operations on each lane's path
  // combined (null: nothing, the identity); the root's goes to the accumulator
  RIVR_NOINLINE void delta(Block* b, Inst* x) {
    u32 id = chain[x->id];
    Red& r = reds[id];
    if (r.dep != ~0u || (r.minMax() && x != r.root))
      return;
    Inst *p, *q;
    if (r.prod) {
      if (x->op == Op::Add && prodTerm(redX(x), p, q)) {
        Inst* _h0 = vec(q);
        r.acc = make(b, Op::VAccW, r.accTy, r.acc, vec(p), _h0);
      }
      return;
    }
    // a fused absolute difference (sadTerms): the accumulator takes both vectors
    Inst* t = r.accTy && x == r.root && x->op == Op::Add ? redX(x) : nullptr;
    while (t && isExt(t))
      t = t->args[0];
    if (t && dotDead.n && dotDead[t->id] && absDiff(t, p, q)) {
      // (a scalable unit's partial step: the differences' exact sum onto the word)
      if (isVecTy(r.acc->ty)) {
        Inst* _h1 = vec(q);
        r.acc = make(b, Op::VAccW, r.accTy, r.acc, vec(p), _h1);
      } else
        r.acc = mkW(b, Op::Add, r.acc, sum(b, absDiffInst(b, t), curVl));
      return;
    }
    Op op = comb(r);
    if (op == Op::Add || op == Op::FAdd)
      op = r.op->op;
    auto d = [&](Inst* y) { return role[y->id] == 4 ? nullptr : vmap[y->id]; };
    // t on the lanes of mask m, else v; null the identity: 0, all ones for And
    auto pick = [&](Inst* m, Inst* t, Inst* v) -> Inst* {
      if (t == v)
        return v;
      if (!v)
        return op == Op::And ? mkV(b, Op::Or, notMask(b, m), t) : mkV(b, Op::And, m, t);
      if (!t)
        return op == Op::And ? mkV(b, Op::Or, m, v) : mkV(b, Op::And, notMask(b, m), v);
      return mkV(b, Op::Xor, v, make(b, Op::And, lane, make(b, Op::Xor, lane, t, v), m));
    };
    Inst* v;
    if (r.minMax()) {
      v = vec(r.with);
    } else if (x->op == Op::Phi) {
      v = d(x->args[x->args.n - 1]);
      for (u32 k = x->args.n - 1; k-- > 0;)
        if (!repeated(x, k))
          v = pick(edgeMask(x->bb->preds[k], x->bb), d(x->args[k]), v);
    } else if (isExt(x)) {
      v = d(x->args[0]);
    } else if (x->op == Op::Select) {
      v = pick(condMask(b, x->args[0]), d(x->args[1]), d(x->args[2]));
    } else if (dotOnly()) {
      // each term's VDot onto the scalar accumulator (dotSum: adds only)
      r.acc = make(b, Op::FAdd, r.phi->ty, r.acc, dot(b, redX(x)));
      vmap[x->id] = r.acc;
      return;
    } else {
      Inst *c = d(role[x->args[0]->id] >= 4 ? x->args[0] : x->args[1]), *y = vec(redX(x));
      v = c ? mkV(b, comb(r), c, y) : y;
    }
    bool term = r.perTerm && x->op == Op::Add;
    vmap[x->id] = term ? nullptr : v;
    if ((x != r.root && !term) || !v)
      return;
    // the accumulator: lanes, or a word and the vector's reduction
    // a compare's 0 or 1 is its negated mask: subtracted instead
    if (isVecTy(r.acc->ty)) {
      for (Red& d : reds)
        if (d.dep == id)
          d.acc = mkV(b, Op::Add, d.acc, r.acc);
      // a wider accumulator adds the byte lanes
      if (r.accTy) {
        r.acc = make(b, Op::VAccW, r.accTy, r.acc, v);
        return;
      }
      bool neg = op == Op::Add && v->op == Op::Neg && v->bb == b;
      r.acc = r.minMax() ? minMax(b, op, lane, v, r.acc) : mkV(b, neg ? Op::Sub : op, r.acc, neg ? v->args[0] : v);
      return;
    }
    for (Red& d : reds) {
      if (d.dep != id)
        continue;
      Inst* w0 = d.pre ? mkW(b, Op::Sub, curVl, k(b, 1)) : curVl;
      Inst* _h2 = make(b, Op::VIota, lane, k(b, 0), curVl);
      Inst* w = mkV(b, Op::Sub, make(b, Op::VSplat, lane, w0), _h2);
      Inst* wt = mkW(b, Op::VRed, make(b, Op::Mul, lane, v, w), curVl);
      wt->imm = (i64)Op::Add;
      d.acc = mkW(b, Op::Add, make(b, Op::Add, IT_W, d.acc, make(b, Op::Mul, IT_W, curVl, r.acc)), wt);
    }
    u8 ty = isFloat(r) ? r.phi->ty : (u8)IT_W;
    if (isFloat(r) && !M.assoc && !r.minMax()) {
      if (op == Op::FSub)
        v = mkV(b, Op::FNeg, v);
      Inst* s = make(b, Op::VRed, ty, v, curVl, r.acc);
      s->imm = (i64)Op::FAdd;
      s->aux = 2;
      r.acc = s;
      return;
    }
    Inst* s = make(b, Op::VRed, ty, v, curVl);
    s->imm = (i64)comb(r);
    s->aux = flushAt || r.accTy || r.exactSum ? 1 : 0;
    s = redWord(b, r, s);
    r.acc = r.minMax() ? minMax(b, op, ty, s, r.acc) : make(b, op, ty, r.acc, s);
  }

  // VLoad and VStore aux 2: an access aligned by the checks (narrower elements
  // to their bytes, where the unit needs it)
  u32 aligned(const Mem& m) { return U.align >= vbytes() && !unal && m.st == 1 && (m.sz == S || !U.alignOpt) ? 2 : 0; }
  // the access of a load's vector: its own, a group's structures
  Mem streamOf(u32 j) { return grp[j] == ~0u ? mem[j] : groupMem(groups[grp[j]]); }
  static Mem groupMem(const Group& g) { return Mem{nullptr, g.base, g.start, g.sz, nullptr, g.st}; }
  static bool sameAt(const Mem& a, const Mem& b) { return same(a, b) && a.disp == b.disp && a.sz == b.sz && a.st == b.st; }
  // a load after an aliasing store in the vector body: cannot pre-load ahead
  // of later copies (VUnpack) or carry a previous aligned vector (VRealign)
  RIVR_NOINLINE bool loadAfterStore(u32 j) {
    u32 pj = vpos(j);
    const Mem& p = mem[j];
    for (u32 s = 0; s < mem.n; s++) {
      if (mem[s].op->op != Op::Store || vpos(s) >= pj)
        continue;
      const Mem& q = mem[s];
      if (same(q, p))
        return true;
      if (!mayAliasBase(M, q.base, p.base, true))
        continue;
      if (q.sz == p.sz && q.st == 1 && p.st == 1)
        return true;
    }
    return false;
  }
  // a load of narrower elements that unpacks whole vectors: their parts
  RIVR_NOINLINE u32 parts(u32 j) {
    bool whole = U.unpack;
    if (U.widen)
      for (Inst* u : mem[j].op->users)
        whole |= u->id < narrow.n && narrow[u->id];
    return whole && wholeLoad(j) ? S / mem[j].sz : 1;
  }
  RIVR_NOINLINE bool wholeLoad(u32 j) {
    const Mem& m = mem[j];
    return m.op->op == Op::Load && grp[j] == ~0u && m.st == 1 && m.sz < S && !m.rev && !loadAfterStore(j);
  }
  // a store of narrower elements that packs parts vectors into a whole one
  // (VNarrow) at the last of them: no load may read its bytes before (bases
  // disjoint across the copies of a guarded vector loop, noAliasPair)
  RIVR_NOINLINE u32 packs(u32 j) {
    const Mem& m = mem[j];
    if (!U.bytes || m.op->op != Op::Store || grp[j] != ~0u || m.st != 1 || m.sz >= S || m.rev || slast[j] != ~0u || isVecFloat(lane))
      return 1;
    for (u32 cur = S / 2; cur >= m.sz; cur /= 2)
      if (!(U.caps[laneType(cur) - IT_V8] & VC_NARROW))
        return 1;
    for (u32 q = 0; q < mem.n; q++) {
      if (q == j)
        continue;
      const Mem& p = mem[q];
      bool apart = (inVecLoop && (noAliasPair || p.sz != m.sz || p.st != 1)) || !mayAliasBase(M, m.base, p.base, p.op->op == Op::Load);
      if ((p.op->op == Op::Load || p.op->op == Op::Store) && (sameBase(m, p) || !apart))
        return 1;
    }
    return S / m.sz;
  }
  // the copies of a step that share one load of whole vectors of structures
  RIVR_NOINLINE u32 segParts(u32 j) {
    const Group& g = groups[grp[j]];
    return U.unpack && g.seg && g.sz < S && !isVecFloat(lane) && !loadAfterStore(j) ? S / g.sz : 1;
  }
  // a load that realigns: whole vectors, one per step (unpacked: per parts vectors)
  RIVR_NOINLINE bool realignable(u32 j) {
    if (!U.realign || mem[j].op->op != Op::Load || loadAfterStore(j))
      return false;
    for (Inst* u : mem[j].op->users)
      if (U.ralSad && !dbg(u) && !(dotDead.n && dotDead[u->id] == 2))
        return false;
    if (grp[j] == ~0u)
      return mem[j].st == 1 && (mem[j].sz == S || parts(j) > 1);
    const Group& g = groups[grp[j]];
    return (!g.seg && g.st * g.sz == S) || g.dotb;
  }
  // the streams of the vector loops from index i: those of loads not at the
  // peeled array, their permute controls (the address modulo the vector)
  RIVR_NOINLINE void openStreams(Inst* i) {
    streams.clear();
    for (Group& g : groups)
      if (g.perm && U.realign && window(g) % U.bytes == 0)
        g.ctl = make(G, Op::VAlignCtl, IT_V8, saddr(G, g.base, g.st * g.sz, g.start, i, 0));
    for (u32 j = 0; ral && j < mem.n; j++) {
      Mem m = streamOf(j);
      bool dup = !realignable(j) || (peel != ~0u && sameAt(m, streamOf(peel)));
      for (const Stream& s : streams)
        dup |= sameAt(s.m, m);
      if (!dup)
        streams.push(Stream{m, streams.n < ralCtl ? make(G, Op::VAlignCtl, IT_V8, addr(G, m, i)) : nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
                            parts(j) > 1 || (grp[j] != ~0u && groups[grp[j]].dotb) ? laneType(m.sz) : vty(mem[j].op), parts(j),
                            streams.n < ncarry && !U.ralSad});
    }
  }
  RIVR_NOINLINE u8 groupTc(u32 gi) {
    u8 tc = TC_ANY;
    bool first = true;
    for (u32 j = 0; j < mem.n; j++)
      if (grp[j] == gi) {
        if (first) {
          tc = mem[j].op->tc;
          first = false;
        } else if (mem[j].op->tc != tc)
          return TC_ANY;
      }
    return tc;
  }
  // the vector at a of a load: aligned, or realigned by its stream from the
  // previous aligned vector and the one of its last byte (never a later one)
  RIVR_NOINLINE Inst* vload(Block* b, const Mem& m, Inst* a, Inst* vl, u8 ty, u8 tc = TC_ANY, bool noStream = false) {
    if (tc == TC_ANY && m.op)
      tc = m.op->tc;
    Stream* s = nullptr;
    if (!noStream)
      for (Stream& t : streams)
        if (sameAt(t.m, m) && t.live)
          s = &t;
    if (!s) {
      Inst* v = make(b, Op::VLoad, ty, a, vl);
      v->tc = tc;
      return v;
    }
    if (s->at == a)
      return s->v;
    Inst* hi = make(b, Op::VLoad, ty, make(b, Op::Add, IT_W, a, k(b, vbytes() - 1)), vl);
    hi->size = (u8)laneBytes(ty);
    hi->aux = 3;
    hi->tc = tc;
    Inst* lo = s->prev;
    if (!s->carry) {
      lo = make(b, Op::VLoad, ty, a, vl);
      lo->size = hi->size;
      lo->aux = 3;
      lo->tc = tc;
    }
    s->at = a;
    s->v = make(b, Op::VRealign, ty, lo, hi, s->ctl ? s->ctl : make(b, Op::VAlignCtl, IT_V8, a));
    s->prev = hi;
    return s->v;
  }
  // a scalable accumulator's vl lanes summed exactly into a word
  RIVR_NOINLINE Inst* sum(Block* b, Inst* acc, Inst* vl) {
    Inst* s = mkW(b, Op::VRed, acc, vl);
    s->imm = (i64)Op::Add;
    s->aux = 1;
    return s;
  }
  // whole vectors of a scalable unit: a VLen of more than twice its lanes
  RIVR_NOINLINE Inst* vlen(Block* b) {
    Inst* v = mkW(b, Op::VLen, k(b, WHOLE));
    v->imm = S;
    return v;
  }
  // a fixed width accumulator's lanes combined: VRed in registers (VC_RED) or
  // stored to a stack slot and loaded back one by one
  RIVR_NOINLINE Inst* lanes(Block* b, const Red& r) {
    if (isFloat(r) && !r.minMax() && (caps() & VC_RED)) {
      Inst* s = make(b, Op::VRed, r.phi->ty, r.acc, k(b, vbytes() / S));
      s->imm = (i64)Op::FAdd;
      return s;
    }
    return lanes(b, r.acc, comb(r), r.exactSum);
  }
  // (integer accumulators in their own lanes: a wider one's, VAccW)
  RIVR_NOINLINE Inst* lanes(Block* b, Inst* acc, Op comb, bool exact = true) {
    u32 S = isVecFloat(lane) ? this->S : laneBytes(acc->ty);
    if (!isVecFloat(lane) && comb == Op::Add && (U.caps[acc->ty - IT_V8] & VC_RED)) {
      Inst* s = mkW(b, Op::VRed, acc, k(b, vbytes() / S));
      s->imm = (i64)Op::Add;
      s->aux = exact ? 1 : 0;
      return s;
    }
    u32 n = vbytes() / S;
    Inst* s = mkW(b, Op::Slot);
    s->imm = f->slots.n;
    f->slots.push(Slot{vbytes(), U.align > 16 ? U.align : 16});
    Inst* st = make(b, Op::VStore, IT_VOID, s, acc, k(b, n));
    st->size = (u8)S;
    Inst* v = nullptr;
    u32 W = M.wordBits / 8;
    if (!isVecFloat(lane) && (comb == Op::Or || comb == Op::Xor || comb == Op::And) && S < W && U.bytes % W == 0) {
      for (u32 j = 0; j < U.bytes / W; j++) {
        Inst* l = mkW(b, Op::Load, j ? make(b, Op::Add, IT_W, s, k(b, j * W)) : s);
        l->size = (u8)W;
        v = v ? mkW(b, comb, v, l) : l;
      }
      for (u32 sh = M.wordBits / 2; sh >= 8 * S; sh /= 2)
        v = mkW(b, comb, v, make(b, Op::ShrL, IT_W, v, k(b, sh)));
      return mkW(b, Op::And, v, k(b, (i64)((1ull << (8 * S)) - 1)));
    }
    for (u32 j = 0; j < n; j++) {
      u8 ty = isVecFloat(lane) ? laneTy(lane) : (u8)IT_W;
      Inst* l = make(b, Op::Load, ty, j ? make(b, Op::Add, IT_W, s, k(b, j * S)) : s);
      l->size = (u8)S;
      l->sign = comb == Op::SMin || comb == Op::SMax;
      v = !v ? l : comb == Op::FMin || comb == Op::FMax ? minMax(b, comb, ty, l, v)
                                                        : make(b, comb, ty, v, l);
    }
    return v;
  }

  // vector q of a group's whole vectors, lanes of type ty, at a
  RIVR_NOINLINE Inst* loadWhole(Block* b, u8 ty, u32 sz, Inst* a, u32 q, u8 tc) {
    Inst* v = make(b, Op::VLoad, ty, q ? mkW(b, Op::Add, a, k(b, (i64)q * U.bytes)) : a, k(b, U.bytes / sz));
    v->size = (u8)sz;
    v->aux = U.align >= U.bytes && !unal ? 2 : 0;
    v->tc = tc;
    return v;
  }
  RIVR_NOINLINE void storeWhole(Block* b, Inst* v, u32 sz, Inst* a, u32 q, u8 tc) {
    Inst* l = k(b, U.bytes / sz);
    Inst* st = make(b, Op::VStore, IT_VOID, q ? mkW(b, Op::Add, a, k(b, (i64)q * U.bytes)) : a, v, l);
    st->size = (u8)sz;
    st->aux = U.align >= U.bytes && !U.alignOpt ? 2 : 0;
    st->tc = tc;
  }
  // the splat of constant c in lanes of ty, made once in the preheader
  RIVR_NOINLINE Inst* maskSplat(u8 ty, u64 c) {
    for (Inst* m : maskSplats)
      if (m->ty == ty && (u64)m->args[0]->imm == c)
        return m;
    maskSplats.push(make(G, Op::VSplat, ty, k(G, (i64)c)));
    return maskSplats.back();
  }
  // a copied group without permutes: whole structures, shifted and masked
  RIVR_NOINLINE void copyMember(Block* b, const Group& g, Inst* x, Inst* a, u8 tc) {
    u32 w = g.st * g.sz;
    u8 ty = laneType(w);
    if (!g.store) {
      for (u32 q = 0; q < w / S; q++)
        psrc[g.src + q] = loadWhole(b, ty, w, a, q, tc);
      return;
    }
    Vec<Move> ms;
    u64 konst;
    u32 src = groups[moves(g, ms, konst)].src;
    for (u32 q = 0; q < w / S; q++) {
      Inst* v = konst ? maskSplat(ty, konst) : nullptr;
      for (const Move& m : ms) {
        Inst* y = psrc[src + q];
        if (m.up)
          y = make(b, m.up > 0 ? Op::Shl : Op::ShrL, ty, y, k(b, m.up > 0 ? m.up : -m.up));
        if (!shiftOnly(m, 8 * w))
          y = make(b, Op::And, ty, y, maskSplat(ty, m.mask));
        v = v ? make(b, Op::Or, ty, v, y) : y;
      }
      storeWhole(b, v, w, a, q, tc);
    }
  }
  RIVR_NOINLINE Inst* zip(Block* b, Inst* x, Inst* y, u32 imm) {
    Inst* v = mkV(b, Op::VZip, x, y);
    v->imm = imm;
    return v;
  }
  // a zipped group: at a load's first member all fields, by halving their
  // distance (even and odd lanes) in each of log2(st) passes; the inverse at
  // a store's last (the perfect shuffle: Stone, "Parallel processing with the
  // perfect shuffle", IEEE TC 1971)
  RIVR_NOINLINE void zipMember(Block* b, const Group& g, Inst* a, u8 tc) {
    u32 n = g.st * g.sz / S, r = S / g.sz, w = 8 * g.sz;
    Vec<Inst*> v, t;
    t.resize(n);
    if (!g.store) {
      for (u32 q = 0; q < n; q++)
        v.push(loadWhole(b, lane, S, a, q, tc));
      for (u32 d = 1; d < n; d *= 2) {
        // v[q * d + p]: field p modulo d of the q-th part
        for (u32 q = 0; q < n / d / 2; q++)
          for (u32 p = 0; p < d; p++)
            for (u32 o = 0; o < 2; o++)
              t[q * 2 * d + p + o * d] = zip(b, v[2 * q * d + p], v[(2 * q + 1) * d + p], 2 + o);
        for (u32 q = 0; q < n; q++)
          v[q] = t[q];
      }
      for (u32 p = 0; p < n; p++)
        psrc[g.src + p] = v[p];
      return;
    }
    for (u32 q = 0; q < n; q++) {
      Inst* y = nullptr;
      for (u32 p = 0; p < r; p++) {
        u32 at = w * (M.bigEndian ? r - 1 - p : p);
        Inst* f = vec(stored(g, q * r + p));
        if (at + w < 8 * S)
          f = mkV(b, Op::And, f, maskSplat(lane, lowMask(w)));
        if (at)
          f = mkV(b, Op::Shl, f, k(b, at));
        y = y ? mkV(b, Op::Or, y, f) : f;
      }
      v.push(y);
    }
    for (u32 d = 1; d < n; d *= 2) {
      for (u32 q = 0; q < n; q++)
        t[q] = zip(b, v[q / 2], v[q / 2 + n / 2], q & 1);
      for (u32 q = 0; q < n; q++)
        v[q] = t[q];
    }
    for (u32 q = 0; q < n; q++)
      storeWhole(b, v[q], S, a, q, tc);
  }

  // a group member of the body: the structures loaded at the first, a field
  // from them; stored at the last member
  RIVR_NOINLINE void member(Block* b, Inst* x, Inst* idx, i64 off, Inst* vl) {
    u32 mi = memIdx(x);
    Group& g = groups[grp[mi]];
    u32 w = 8 * g.sz, whole = g.st * w, bits = 8 * S;
    auto at = [&](u32 pos) { return w * (M.bigEndian ? g.st - 1 - pos : pos); };
    auto mask = [&](u32 lb) -> Inst* {
      Inst*& m = fieldMask[log2u(lb)][log2u(g.sz)];
      if (!m)
        m = make(G, Op::VSplat, laneType(lb), k(G, (i64)((1ull << w) - 1)));
      return m;
    };
    if (g.perm) {
      permMember(b, g, x, mi, idx, off);
      return;
    }
    if (g.zip || g.copy) {
      if (x == (g.store ? g.last : g.first)) {
        Inst* a = saddr(b, g.base, g.st * g.sz, g.start, idx, off);
        g.zip ? zipMember(b, g, a, groupTc(grp[mi])) : copyMember(b, g, x, a, groupTc(grp[mi]));
      }
      if (g.zip && !g.store)
        vmap[x->id] = psrc[g.src + fieldOf(mi)];
      return;
    }
    if (packedNarrow(g)) {
      u8 gtc = groupTc(grp[mi]);
      u32 wb = g.st * g.sz, ratio = wb / S, wbits = 8 * wb;
      u8 wty = laneType(wb);
      if (x == g.first) {
        Inst* a0 = saddr(b, g.base, wb, g.start, idx, off);
        for (u32 q = 0; q < ratio; q++)
          psrc[g.src + q] = loadWhole(b, wty, wb, a0, q, gtc);
      }
      u32 pos = (u32)((mem[mi].disp - g.start) / g.sz), sh = at(pos);
      Vec<Inst*> vs;
      for (u32 q = 0; q < ratio; q++) {
        Inst* v = psrc[g.src + q];
        if (g.sz == S) {
          if (sh)
            v = make(b, Op::ShrL, wty, v, k(b, sh));
        } else if (x->sign) {
          u32 up = wbits - sh - w;
          if (up)
            v = make(b, Op::Shl, wty, v, k(b, up));
          v = make(b, Op::ShrA, wty, v, k(b, wbits - w));
        } else {
          if (sh)
            v = make(b, Op::ShrL, wty, v, k(b, sh));
          if (sh + w < wbits)
            v = make(b, Op::And, wty, v, mask(wb));
        }
        vs.push(v);
      }
      bool fitSign = g.sz < S;
      for (u32 cur = wb / 2; cur >= S; cur /= 2) {
        u8 nty = laneType(cur);
        u32 n = vs.n / 2;
        for (u32 q = 0; q < n; q++) {
          Inst* nv = make(b, Op::VNarrow, nty, vs[2 * q], vs[2 * q + 1]);
          nv->aux = fitSign ? 1 : 0;
          vs[q] = nv;
        }
        vs.resize(n);
      }
      vmap[x->id] = vs[0];
      return;
    }
    if (x->op == Op::Load) {
      u32 pos = (u32)((mem[mi].disp - g.start) / g.sz);
      u32 np = segParts(mi);
      if (np > 1 && curCopies >= np && curCopies % np == 0) {
        u32 part = (u32)(off / (vbytes() / S)) % np;
        if (!part) {
          if (x == g.first) {
            Inst* _h0 = k(b, vbytes() / g.sz);
            g.v = make(b, Op::VLoad, laneType(g.sz), saddr(b, g.base, g.st * g.sz, g.start, idx, off), _h0);
            g.v->size = (u8)g.sz;
            g.v->imm = g.st;
            g.v->tc = groupTc(grp[mi]);
          }
          Inst* f = make(b, Op::VField, laneType(g.sz), g.v);
          f->imm = pos;
          f->size = (u8)g.sz;
          f->sign = x->sign;
          this->whole[mi] = f;
        }
        Inst* u = mkV(b, Op::VUnpack, this->whole[mi]);
        u->imm = part;
        u->size = (u8)g.sz;
        u->sign = x->sign;
        vmap[x->id] = u;
        return;
      }
      if (x == g.first) {
        g.v = vload(b, streamOf(mi), saddr(b, g.base, g.st * g.sz, g.start, idx, off), vl, lane, groupTc(grp[mi]),
                    loadAfterStore(mi));
        if (g.v->op == Op::VLoad) {
          g.v->size = (u8)(g.seg ? g.sz : g.st * g.sz);
          g.v->imm = g.seg ? g.st : 0;
        }
      }
      Inst* v = g.v;
      if (g.seg) {
        v = mkV(b, Op::VField, g.v);
        v->imm = pos;
        v->size = (u8)g.sz;
        v->sign = x->sign;
      } else if (x->sign) {
        // up to the lane's top, arithmetically back
        u32 up = bits - at(pos) - w;
        if (up)
          v = mkV(b, Op::Shl, v, k(b, up));
        if (bits > w)
          v = mkV(b, Op::ShrA, v, k(b, bits - w));
      } else {
        // down, masked unless the top of the structure
        if (at(pos))
          v = mkV(b, Op::ShrL, v, k(b, at(pos)));
        if (at(pos) + w < whole)
          v = mkV(b, Op::And, v, mask(S));
      }
      vmap[x->id] = v;
      return;
    }
    if (x != g.last)
      return;
    Vec<Inst*> fs;
    fs.resize(g.st);
    for (u32 j = 0; j < mem.n; j++)
      if (grp[j] == grp[mi])
        fs[(u32)((mem[j].disp - g.start) / g.sz)] = vec(mem[j].op->args[1]);
    Inst *a = saddr(b, g.base, g.st * g.sz, g.start, idx, off), *v = nullptr;
    u8 gtc = groupTc(grp[mi]);
    if (g.seg) {
      Inst* st = make(b, Op::VStore, IT_VOID, a);
      for (Inst* y : fs)
        addArg(st, y);
      addArg(st, vl);
      st->imm = g.st;
      st->size = (u8)g.sz;
      st->tc = gtc;
      return;
    }
    // the fields masked (the top one truncated or shifted out), shifted and or'ed
    for (u32 pos = 0; pos < g.st; pos++) {
      Inst* y = fs[pos];
      if (at(pos) + w < whole)
        y = mkV(b, Op::And, y, mask(S));
      if (at(pos))
        y = mkV(b, Op::Shl, y, k(b, at(pos)));
      v = v ? mkV(b, Op::Or, v, y) : y;
    }
    Inst* st = make(b, Op::VStore, IT_VOID, a, v, vl);
    st->size = (u8)(g.st * g.sz);
    // units that need alignment: the peel and its checks align a group's start
    st->aux = U.align >= vbytes() && !U.alignOpt ? 2 : 0;
    st->tc = gtc;
  }

  // a member of a permuted group: the sources loaded at the first, a field
  // permuted from them; the pieces permuted from the fields and stored at the last
  RIVR_NOINLINE void permMember(Block* b, const Group& g, Inst* x, u32 mi, Inst* idx, i64 off) {
    u8 gtc = groupTc(grp[mi]);
    Inst* a = x == (x->op == Op::Load ? g.first : g.last) ? saddr(b, g.base, g.st * g.sz, g.start, idx, off) : nullptr;
    auto at = [&](u32 q) { return srcOff(g, q) ? mkW(b, Op::Add, a, k(b, srcOff(g, q))) : a; };
    Vec<Part> ps;
    Vec<Inst*> fs;
    if (x->op == Op::Load) {
      Inst *hi = nullptr, *ctl0 = nullptr;
      for (u32 q = 0; x == g.first && q < pieces(g); q++) {
        auto load = [&](Inst* p, u8 aux) {
          Inst* v = make(b, Op::VLoad, IT_V8, p, k(b, U.bytes));
          v->size = 1;
          v->aux = aux;
          v->tc = gtc;
          return v;
        };
        if (U.realign) {
          // the aligned vectors of the block's first and last byte, the last one the next block's first
          Inst* p = at(q);
          bool next = q && srcOff(g, q) == q * U.perm;
          Inst* lo = next ? hi : load(p, 3);
          if (!next)
            ctl0 = g.ctl ? g.ctl : make(b, Op::VAlignCtl, IT_V8, p);
          hi = load(mkW(b, Op::Add, a, k(b, srcOff(g, q) + U.perm - 1)), 3);
          psrc[g.src + q] = make(b, Op::VRealign, IT_V8, lo, hi, ctl0);
          continue;
        }
        if (looseOrder()) {
          psrc[g.src + q] = loadWhole(b, IT_V8, 1, a, q, gtc);
          continue;
        }
        Inst* v = load(at(q), 4);
        v->imm = window(g);
        psrc[g.src + q] = v;
      }
      if (onlyCopied(x))
        return;
      bool tp = top(g, x);
      loadParts(g, fieldOf(mi), tp, ps);
      Inst* v = permuted(b, lane, ps, fs);
      vmap[x->id] = tp ? mkV(b, Op::ShrA, v, k(b, 8 * (S - g.sz))) : v;
      return;
    }
    if (x != g.last)
      return;
    fs.resize(g.st);
    for (u32 q = 0; q < pieces(g); q++) {
      storeParts(g, q, g.copy, ps);
      for (const Part& p : ps)
        if (p.from & FIELD)
          fs[p.from & ~FIELD] = vec(stored(g, p.from & ~FIELD));
      Inst* v = permuted(b, IT_V8, ps, fs);
      if (looseOrder()) {
        storeWhole(b, v, 1u << (v->ty - IT_V8), a, q, gtc);
        continue;
      }
      Inst* _h1 = k(b, U.bytes);
      Inst* st = make(b, Op::VStore, IT_VOID, at(q), v, _h1);
      u32 w = window(g) - srcOff(g, q);
      st->size = (u8)(w < U.perm ? w : U.perm);
      st->aux = 4;
      st->imm = window(g);
      st->tc = gtc;
    }
  }

  // weighted horizontal sum of fixed-width accumulator acc: sum_j w[j] * acc[j]
  // where w[j] = L - j (post-update) or L - 1 - j (pre-update)
  RIVR_NOINLINE Inst* weightedLanes(Block* b, Inst* acc, bool pre) {
    u32 n = vbytes() / S;
    if (caps() & VC_MUL) {
      Vec<u8> data;
      data.reserve(vbytes());
      for (u32 j = 0; j < n; j++) {
        u64 val = pre ? (u64)(n - 1 - j) : (u64)(n - j);
        for (u32 k = 0; k < S; k++)
          data.push((u8)(val >> (8 * (M.bigEndian ? S - 1 - k : k))));
      }
      Inst* w = rodataVec(std::move(data), lane, S, n, ".Lvwt", b);
      return lanes(b, mkV(b, Op::Mul, acc, w), Op::Add, false);
    }
    Inst* s = mkW(b, Op::Slot);
    s->imm = f->slots.n;
    f->slots.push(Slot{vbytes(), U.align > 16 ? U.align : 16});
    Inst* st = make(b, Op::VStore, IT_VOID, s, acc, k(b, n));
    st->size = (u8)S;
    Inst* v = nullptr;
    for (u32 j = 0; j < n; j++) {
      u64 wt = pre ? (u64)(n - 1 - j) : (u64)(n - j);
      if (!wt)
        continue;
      Inst* l = mkW(b, Op::Load, j ? make(b, Op::Add, IT_W, s, k(b, j * S)) : s);
      l->size = (u8)S;
      Inst* term = wt == 1 ? l : mkW(b, Op::Mul, l, k(b, (i64)wt));
      v = v ? mkW(b, Op::Add, v, term) : term;
    }
    return v ? v : k(b, 0);
  }
  // fixed width: the induction variables' first vectors from the counter's
  // i0 + j: constants j (i0 + j for a constant i0) loaded from .rodata,
  // plus i0 (with peeling the counter a); their steps a * lanes
  RIVR_NOINLINE void inductions(Inst* a) {
    u32 L = vbytes() / S;
    i64 c = a->op == Op::Const ? a->imm : 0;
    Vec<u8> data;
    data.reserve(vbytes());
    for (u32 j = 0; j < L; j++) {
      u64 val = (u64)c + j;
      for (u32 b = 0; b < S; b++)
        data.push((u8)(val >> (8 * (M.bigEndian ? S - 1 - b : b))));
    }
    Inst* v = rodataVec(std::move(data), lane, S, L, ".Lvind");
    vmap[iv->id] = a->op == Op::Const ? v : mkV(G, Op::Add, v, a == iv ? make(G, Op::VSplat, lane, a) : splat(i0));
    curB = G;
    for (Inst* x : seq)
      if (!x->dead && x != iv && laneValue(x) && aff[x->id])
        vmap[x->id] = lane1(G, x);
    for (Ind& d : inds) {
      d.cur = vmap[d.x->id];
      for (const Ind& e : inds)
        if (e.step && coef[e.x->id] == coef[d.x->id])
          d.step = e.step;
      if (!d.step)
        d.step = mkV(G, Op::VSplat, k(G, (i64)((u64)coef[d.x->id] * L)));
    }
  }
  // whole scalable vectors: the same from VIota in b, the steps a * lanes
  RIVR_NOINLINE void wholeInductions(Block* b, Inst* i, Inst* lanes) {
    std::swap(aff, wholeAff);
    curB = b;
    vmap[iv->id] = mkV(b, Op::VIota, i, lanes);
    for (Inst* x : seq)
      if (!x->dead && x != iv && laneValue(x) && aff[x->id])
        vmap[x->id] = lane1(b, x);
    for (Ind& d : inds) {
      d.cur = vmap[d.x->id];
      d.step = mkV(b, Op::VSplat, mkW(b, Op::Mul, lanes, k(b, coef[d.x->id])));
    }
  }
  // the vector of lane value x in block b
  RIVR_NOINLINE Inst* lane1(Block* b, Inst* x) {
    if (x == step) {
      Inst* _h0 = splat(x->args[1]);
      return mkV(b, Op::Add, vec(iv), _h0);
    }
    if (x->op == Op::Phi)
      return phiSel(b, x);
    return x->op == Op::SExt || x->op == Op::ZExt ? ext(b, x) : x->op == Op::Select ? select(b, x)
                                                                                    : laneInst(b, x);
  }

  // one vector of the body for elements idx + off of vl lanes: the blocks in
  // order, each under the OR of its incoming edges' masks unless every path
  // passes it, an edge's mask its block's AND its branch's condition
  RIVR_NOINLINE void body(Block* b, Inst* idx, i64 off, Inst* vl) {
    curB = b;
    curIdx = idx;
    curVl = vl;
    downIdx = nullptr;
    if (!U.bytes && !aff[iv->id])
      vmap[iv->id] = nullptr;
    sval.fill(nullptr);
    for (u32 r = 0; r < R.n; r++) {
      Inst* bm = nullptr;
      for (u32 k = 0; k < R[r]->preds.n && !every[r]; k++) {
        Inst* e = edgeMask(R[r]->preds[k], R[r]);
        u32 j = 0;
        while (R[r]->preds[j] != R[r]->preds[k])
          j++;
        if (j == k)
          bm = bm ? mkV(b, Op::Or, bm, e) : e;
      }
      bmask[r] = bm;
      for (Inst* x : R[r]->insts) {
        if (x->dead || aff[x->id] || pairs[x->id] == PAIR_IN)
          continue;
        if (pairs[x->id] == PAIR_SUM) {
          vmap[x->id] = pairSum(b, x);
          continue;
        }
        if (dotDead.n && dotDead[x->id]) {
          for (Group& g : groups) {
            if (!g.dotb || g.dotRoot != x)
              continue;
            if (!g.dotVec) {
              if (!U.bytes) {
                u32 w = 0;
                for (u32 p = 0; p < 4; p++)
                  w |= (u32)g.dotC[p] << (M.bigEndian ? 24 - 8 * p : 8 * p);
                g.dotVec = make(G, Op::VSplat, IT_V32, k(G, w));
              } else {
                Vec<u8> cb;
                cb.resize(U.bytes);
                for (u32 p = 0; p < U.bytes; p++)
                  cb[p] = g.dotC[p % g.st];
                g.dotVec = rodataVec(std::move(cb), IT_V8, 1, U.bytes, ".Lvdot");
              }
            }
            if (g.dotBias && !dotSign)
              dotSign = make(G, Op::VSplat, U.bytes ? IT_V8 : IT_V32, k(G, U.bytes ? 0x80 : 0x80808080u));
            if (g.dotOff && !g.dotOffVec)
              g.dotOffVec = make(G, Op::VSplat, IT_V16, k(G, g.dotOff));
            // whole vectors of the structures, realigned where the loop does
            const Mem& gm = groupMem(g);
            auto ld = [&](Inst* a) {
              if (!U.bytes) {
                Inst* v = make(b, Op::VLoad, IT_V32, a, vl);
                v->size = 4;
                if (gm.op)
                  v->tc = gm.op->tc;
                return v;
              }
              Inst* v = vload(b, gm, a, k(b, U.bytes), IT_V8);
              if (v->op == Op::VLoad)
                v->size = 1;
              return v;
            };
            Inst* a0 = saddr(b, g.base, g.st, g.start, idx, off);
            Inst* v0 = ld(a0);
            if (g.dotBias)
              v0 = make(b, Op::Xor, v0->ty, dotSign, v0);
            Inst* d;
            if (g.st == 4) {
              Inst* vb = U.bytes ? k(b, U.bytes) : make(G, Op::VLanes, IT_W);
              if (!U.bytes)
                vb->imm = 1;
              Inst* v1 = ld(make(b, Op::Add, IT_W, a0, vb));
              if (g.dotBias)
                v1 = make(b, Op::Xor, v1->ty, dotSign, v1);
              d = make(b, Op::VDotB, IT_V16, v0, v1, g.dotVec);
            } else {
              d = make(b, Op::VDotB, IT_V16, v0, g.dotVec);
            }
            d->imm = g.st;
            d->aux = g.dotUns ? 2 : g.dotBias;
            if (g.dotOff)
              d = make(b, Op::Add, IT_V16, d, g.dotOffVec);
            vmap[x->id] = d;
            break;
          }
          continue;
        }
        if (x == step && stepLane) {
          vmap[x->id] = lane1(b, x);
        } else if ((x->op == Op::Load || x->op == Op::Store) && grp[memIdx(x)] != ~0u) {
          member(b, x, idx, off, vl);
        } else if (x->op == Op::Load) {
          u32 j = memIdx(x), np = parts(j);
          const Mem& m = mem[j];
          if (np > 1 && curCopies >= np && curCopies % np == 0) {
            // unpacked: a whole vector at the first of np vectors, a part each
            u32 part = (u32)(off / (vbytes() / S)) % np;
            if (!part) {
              Inst* _h0 = k(b, vbytes() / m.sz);
              Inst* w = vload(b, m, addr(b, m, idx, off), _h0, laneType(m.sz));
              if (w->op == Op::VLoad) {
                w->size = (u8)m.sz;
                w->aux = aligned(m);
                if (inVecLoop && curCopies >= 2 && noAliasPair)
                  w->ptr = true;
              }
              whole[j] = w;
            }
            vmap[x->id] = unpacked(b, x, whole[j], vty(x), m.sz, part, x->sign && pairs[x->id] != PAIR_LOW);
            continue;
          }
          Inst* v = np > 1 ? make(b, Op::VLoad, vty(x), addr(b, m, idx, off), vl)
                           : vload(b, m, vectorAddr(b, m, idx, off, vl), vl, vty(x), TC_ANY, loadAfterStore(j));
          if (v->op == Op::VLoad) {
            v->size = (u8)m.sz;
            v->sign = x->sign && pairs[x->id] != PAIR_LOW;
            v->tc = x->tc;
            // a narrow load the realigning loops do not stream: misaligned
            v->aux = ral && np > 1 && (peel == ~0u || !sameAt(m, streamOf(peel))) ? 0 : aligned(m);
            if (inVecLoop && curCopies >= 2 && noAliasPair)
              v->ptr = true;
          }
          vmap[x->id] = turned(m) ? reversed(b, v) : v;
        } else if (x->op == Op::Store) {
          u32 j = memIdx(x);
          Inst* v;
          // merged: the value of the last store on each lane's path
          if (slast[j] != ~0u) {
            Inst*& s = sval[slast[j]];
            s = s && bm ? blend(b, bm, x->args[1], nullptr, s) : vec(x->args[1]);
            if (j != slast[j])
              continue;
            v = s;
          } else {
            v = vec(x->args[1]);
          }
          bool clUns = false;
          Inst* cl = slast[j] == ~0u && !bm ? clamped(x, clUns) : nullptr;
          if (cl)
            v = vec(cl);
          if (turned(mem[j]))
            v = reversed(b, v);
          Inst *sa = vectorAddr(b, mem[j], idx, off, vl), *svl = vl;
          u32 np = bm ? 1 : packs(j);
          bool pack = np > 1 && curCopies >= np && curCopies % np == 0;
          if (pack) {
            // packed: the parts' values narrowed pairwise, one whole vector
            // stored at the first part's address
            u32 part = (u32)(off / (vbytes() / S)) % np;
            if (!part)
              whole[j] = sa;
            packed[j * S + part] = v;
            if (part + 1 < np)
              continue;
            Vec<Inst*> vs;
            for (u32 q = 0; q < np; q++)
              vs.push(packed[j * S + q]);
            Range r = range(x->args[1]);
            for (u32 cur = S / 2; cur >= mem[j].sz; cur /= 2) {
              u8 fit = cl ? (clUns && cur == mem[j].sz ? 2 : 1) : fits(r, 8 * cur, true) ? 1
                                                              : fits(r, 8 * cur, false)  ? 2
                                                                                         : 0;
              for (u32 q = 0; q < vs.n / 2; q++) {
                vs[q] = make(b, Op::VNarrow, laneType(cur), vs[2 * q], vs[2 * q + 1]);
                vs[q]->aux = fit;
              }
              vs.resize(vs.n / 2);
            }
            v = vs[0];
            sa = whole[j];
            svl = k(b, vbytes() / mem[j].sz);
          }
          Inst* st = make(b, Op::VStore, IT_VOID, sa, v, svl);
          st->size = (u8)mem[j].sz;
          st->aux = aligned(mem[j]);
          u8 stc = x->tc;
          if (slast[j] != ~0u)
            for (u32 k = 0; k < mem.n; k++)
              if (slast[k] == slast[j] && mem[k].op->tc != stc)
                stc = TC_ANY;
          st->tc = stc;
          if (inVecLoop && curCopies >= 2 && noAliasPair)
            st->ptr = true;
          if (mem[j].sz < S && !isVecFloat(lane) && !pack) {
            bool ufit = true;
            if (slast[j] != ~0u) {
              for (u32 k = 0; k < mem.n && ufit; k++)
                if (slast[k] == slast[j])
                  ufit = fits(range(mem[k].op->args[1]), 8 * mem[j].sz, false);
            } else {
              ufit = fits(range(x->args[1]), 8 * mem[j].sz, false);
            }
            st->sign = cl ? clUns : ufit;
            st->noOvf = cl && !clUns;
          }
          if (deferStores) {
            b->insts.pop();
            deferredStores.push(st);
          }
        } else if (x->op == Op::Br || (x->op == Op::CondBr && (x->tgt[0] == x->tgt[1] || mmBranch(x)))) {
          for (u32 k = 0; k < R[r]->succs.n; k++)
            emask[eoff[r] + k] = bm;
        } else if (x->op == Op::CondBr) {
          Inst *c = condMask(b, x->args[0]), *t = bm ? mkV(b, Op::And, bm, c) : c;
          Inst* e = bm ? mkV(b, Op::Xor, bm, t) : notMask(b, c);
          edges(b, r, [&](u32 k) { return R[r]->succs[k] == x->tgt[0] ? t : e; });
        } else if (x->op == Op::Switch) {
          // the cases' equality masks, the default's where none holds
          Vec<Inst*> eq;
          Inst *v = vec(x->args[0]), *any = nullptr;
          eq.push(nullptr);
          for (u32 k = 1; k < x->args.n; k++) {
            eq.push(mkV(b, Op::Eq, v, vec(x->args[k])));
            any = any ? mkV(b, Op::Or, any, eq.back()) : eq.back();
          }
          edges(b, r, [&](u32 k) {
            Inst* m = k ? eq[k] : any ? notMask(b, any)
                                      : nullptr;
            return !m ? bm : bm ? mkV(b, Op::And, bm, m)
                                : m;
          });
        } else if (role[x->id] == 5) {
          delta(b, x);
        } else if (role[x->id] == 1 && anyCmp(x->op)) {
          masks[x->id] = cmpMask(b, x);
          vmap[x->id] = nullptr;
        } else if (role[x->id] == 1 && narrow[x->id] && curCopies >= S / narrow[x->id] && curCopies % (S / narrow[x->id]) == 0) {
          vmap[x->id] = narrowed(b, x, off);
        } else if (role[x->id] == 1) {
          vmap[x->id] = dotOnly() && x->op == Op::FMul ? nullptr : lane1(b, x);
        }
      }
    }
    if (const u32 n = knownLanes(vl); n && vbytes() > std::max(n * S, 16u) && !reds.n)
      for (Inst* i : b->insts)
        if (isVecTy(i->ty) && isLaneOp(i->op))
          i->size = (u8)std::max(n * S, n * laneBytes(i->ty));
  }

  // whether elements i .. i + count - 1 exist, as the scalar loop counts, and
  // the tail's elements after them (at least one: count 0); ordered: i <= n known
  RIVR_NOINLINE Inst* fits(Block* b, Inst* i, u32 count, bool ordered = false) {
    if (tail)
      count += count ? tail : tail + 1;
    if (!count)
      return mkW(b, cmp->op, i, use(n, b));
    Inst* nv = use(n, b);
    Inst* rem = mkW(b, Op::Sub, nv, i);
    Inst* ge = mkW(b, Op::LeU, k(b, count), rem);
    return ordered ? ge : mkW(b, Op::And, make(b, cmp->op, IT_W, i, nv), ge);
  }
  // the same for a count in a word
  RIVR_NOINLINE Inst* fitsV(Block* b, Inst* i, Inst* count, bool ordered = false) {
    Inst* c = tail ? mkW(b, Op::Add, count, k(b, tail)) : count;
    Inst* nv = use(n, b);
    Inst* rem = mkW(b, Op::Sub, nv, i);
    Inst* ge = mkW(b, Op::LeU, c, rem);
    return ordered ? ge : mkW(b, Op::And, make(b, cmp->op, IT_W, i, nv), ge);
  }

  // a rotated loop of copies full vectors per step, or of one partial vector
  // per step (copies 0): cur tests the first step; afterwards cur is the
  // exit and i the index there. Scalable units: one whole vector (copies 1)
  // of VLen(WHOLE) lanes for narrow sums, whose lanes stay defined
  RIVR_NOINLINE Inst* pairTree(Block* b, Op op, Inst* const* v, u32 n) {
    if (n <= 1)
      return v[0];
    Vec<Inst*> ts;
    ts.reserve(n);
    for (u32 j = 0; j < n; j++)
      ts.push(v[j]);
    for (u32 w = 1; w < n; w *= 2)
      for (u32 j = 0; j + w < n; j += 2 * w)
        ts[j] = op == Op::SMin || op == Op::SMax ? minMax(b, op, ts[j]->ty, ts[j], ts[j + w]) : make(b, op, ts[j]->ty, ts[j], ts[j + w]);
    return ts[0];
  }
  RIVR_NOINLINE void latchBr(Block* from, Block* back, Block* out, bool counted, bool eqEnd, Inst* cPhi, Inst* cZero,
                             Inst* cNext, Inst* cLim, Inst* vi1, Inst* vLim, u32 step) {
    if (counted) {
      condbr(from, mkW(from, Op::LtU, cNext, cLim), back, out);
      addArg(cPhi, cZero);
      addArg(cPhi, cNext);
    } else if (eqEnd)
      condbr(from, mkW(from, Op::Ne, vi1, vLim), back, out);
    else if (vLim)
      condbr(from, mkW(from, cmp->op, vi1, vLim), back, out);
    else
      condbr(from, fits(from, vi1, step, true), back, out);
  }
  RIVR_NOINLINE void emitWredEpilogue(Block* lxit, Block* exit, const Vec<Inst*>& acc, u32 c, Inst* lv, Inst* vi1,
                                      Inst* i, Vec<Inst*>& wout) {
    wout.resize(reds.n);
    Inst* total = hasDep() ? mkW(lxit, Op::Sub, vi1, i) : nullptr;
    for (u32 q = 0; q < reds.n; q++) {
      Red& r = reds[q];
      if (r.dep == ~0u)
        continue;
      Inst* sp = mkW(lxit, Op::VRed, acc[q * c], lv);
      sp->imm = (i64)Op::Add;
      Inst* w0 = r.pre ? mkW(lxit, Op::Sub, lv, k(lxit, 1)) : lv;
      Inst* _h0 = make(lxit, Op::VIota, lane, k(lxit, 0), lv);
      Inst* w = mkV(lxit, Op::Sub, make(lxit, Op::VSplat, lane, w0), _h0);
      Inst* sw = mkW(lxit, Op::VRed, make(lxit, Op::Mul, lane, acc[r.dep * c], w), lv);
      sw->imm = (i64)Op::Add;
      Inst* ta = mkW(lxit, Op::Mul, total, reds[r.dep].wide);
      Inst* tp = mkW(lxit, Op::Mul, sp, lv);
      Inst* _h1 = make(lxit, Op::Add, IT_W, tp, sw);
      wout[q] = mkW(lxit, Op::Add, make(lxit, Op::Add, IT_W, r.wide, ta), _h1);
    }
    for (u32 q = 0; q < reds.n; q++) {
      Red& r = reds[q];
      if (r.dep != ~0u)
        continue;
      if (!isVecTy(acc[q * c]->ty)) {
        wout[q] = acc[q * c];
        continue;
      }
      Inst* t0 = pairTree(lxit, comb(r), &acc[q * c], c);
      u8 ty = isFloat(r) ? r.phi->ty : (u8)IT_W;
      Inst* s = make(lxit, Op::VRed, ty, t0, lv);
      s->imm = (i64)comb(r);
      s->aux = r.accTy || r.exactSum ? 1 : 0;
      wout[q] = join(lxit, r, ty, r.wide, redWord(lxit, r, s));
    }
    br(lxit, exit);
  }
  RIVR_NOINLINE bool canDeferLoopStores(u32 copies, u32& batch) {
    batch = copies;
    if (copies <= 1 || hasDep())
      return false;
    bool hasReadGrp = false;
    for (const Group& g : groups) {
      if (g.store)
        return false;
      if (!g.dotb)
        hasReadGrp = true;
    }
    u32 nstores = 0;
    for (u32 j = 0; j < mem.n; j++) {
      if (mem[j].op->op == Op::Store) {
        if (slast[j] == ~0u || slast[j] == j)
          nstores++;
        for (u32 q = 0; q < mem.n; q++)
          if (mem[q].op->op == Op::Load && same(mem[j], mem[q]) && mem[j].disp != mem[q].disp)
            return false;
      } else if (loadAfterStore(j)) {
        return false;
      }
    }
    if (hasReadGrp && nstores <= 1)
      return false;
    while (batch > 1 && regNeed + nstores * batch + 2 > U.regs)
      batch /= 2;
    return nstores && batch > 1;
  }
  struct LoopCtx {
    Block *pre, *outer, *b, *exit;
    bool counted, whole, fl, flCombine, wred;
    u32 c, step, steps;
    Inst *i, *vi, *ovi, *vi1, *ki, *oki, *zero, *ki1;
    Inst *stepV, *trips, *end, *wend, *ktrips, *chunkK, *chunkEnd, *lv, *vl;
    Vec<Inst*> owph, osphi, odph, in, ph, acc, din, dph, wout;
  };
  RIVR_NOINLINE void setupFlushChunk(LoopCtx& x) {
    Inst* chunkSpan = nullptr;
    if (x.end)
      chunkSpan = k(x.pre, (i64)((u64)x.steps * x.step));
    else if (x.wend) {
      Inst* _h0 = k(x.pre, x.steps);
      chunkSpan = mkW(x.pre, Op::Mul, x.whole ? x.stepV : k(x.pre, x.step), _h0);
    }
    br(x.pre, x.outer);
    if (x.counted) {
      Inst* krem = mkW(x.outer, Op::Sub, x.trips, x.oki);
      Inst* _h1 = k(x.outer, x.steps);
      x.ktrips = make(x.outer, Op::Select, IT_W, mkW(x.outer, Op::LtU, krem, k(x.outer, x.steps)), krem, _h1);
      x.chunkK = mkW(x.outer, Op::Add, x.oki, x.ktrips);
    } else {
      Inst* lim = x.end ? x.end : x.wend;
      Inst* remE = mkW(x.outer, Op::Sub, lim, x.ovi);
      Inst* take = make(x.outer, Op::Select, IT_W, mkW(x.outer, Op::LtU, remE, chunkSpan), remE, chunkSpan);
      x.chunkEnd = mkW(x.outer, Op::Add, x.ovi, take);
    }
    br(x.outer, x.b);
  }
  RIVR_NOINLINE void emitFlushEpilogue(LoopCtx& x) {
    Block* F = block();
    latchBr(x.b, x.b, F, x.counted, x.end != nullptr, x.ki, x.zero, x.ki1, x.ktrips, x.vi1, x.chunkEnd, x.step);
    Inst* flv = x.whole ? x.lv : x.vl;
    for (u32 q = 0; q < reds.n; q++) {
      Inst* red;
      if (x.flCombine) {
        Inst* t0 = pairTree(F, Op::Add, &x.acc[q * x.c], x.c);
        red = x.whole ? sum(F, t0, flv) : this->lanes(F, t0, Op::Add);
      } else {
        Vec<Inst*> rs;
        for (u32 j = 0; j < x.c; j++)
          rs.push(x.whole ? sum(F, x.acc[q * x.c + j], flv) : this->lanes(F, x.acc[q * x.c + j], Op::Add));
        red = pairTree(F, Op::Add, rs.p, x.c);
      }
      Inst* wf = mkW(F, Op::Add, x.owph[q], red);
      x.wout.push(wf);
      addArg(x.owph[q], reds[q].wide);
      addArg(x.owph[q], wf);
    }
    latchBr(F, x.outer, x.exit, x.counted, x.end != nullptr, x.oki, x.zero, x.chunkK, x.trips, x.vi1, x.end ? x.end : x.wend, x.step);
    addArg(x.ovi, x.i);
    addArg(x.ovi, x.vi1);
    addArg(x.vi, x.ovi);
    addArg(x.vi, x.vi1);
    u32 si = 0;
    for (Stream& s : streams)
      if (s.live && s.carry) {
        addArg(x.osphi[si], s.init);
        addArg(x.osphi[si], s.prev);
        addArg(s.phi, x.osphi[si]);
        addArg(s.phi, s.prev);
        si++;
      }
  }
  RIVR_NOINLINE void wireLoopExitPhis(LoopCtx& x) {
    for (u32 j = 0; j < inds.n; j++) {
      if (x.fl) {
        addArg(x.odph[j], x.din[j]);
        addArg(x.odph[j], inds[j].cur);
        addArg(x.dph[j], x.odph[j]);
        addArg(x.dph[j], inds[j].cur);
      } else {
        addArg(x.dph[j], x.din[j]);
        addArg(x.dph[j], inds[j].cur);
      }
      inds[j].cur = mkV(x.exit, Op::Phi, x.din[j], inds[j].cur);
    }
    Vec<Inst*> xs;
    for (u32 q = 0; q < reds.n; q++)
      for (u32 j = 0; j < x.c; j++) {
        Inst* o = x.acc[q * x.c + j];
        addArg(x.ph[q * x.c + j], x.in[q * x.c + j]);
        addArg(x.ph[q * x.c + j], o);
        if (!x.fl && !x.wred)
          xs.push(make(x.exit, Op::Phi, x.ph[q * x.c + j]->ty, x.in[q * x.c + j], o));
      }
    for (u32 q = 0; (x.fl || x.wred) && q < reds.n; q++) {
      u8 ty = isFloat(reds[q]) ? reds[q].phi->ty : (u8)IT_W;
      reds[q].wide = make(x.exit, Op::Phi, ty, reds[q].wide, x.wout[q]);
      reds[q].acc = x.whole ? reds[q].wide : reds[q].accTy ? ident(reds[q])
                                                           : splatK(zeroSplat, 0);
    }
    for (u32 q = 0; !x.fl && !x.wred && q < reds.n; q++)
      reds[q].acc = pairTree(x.exit, comb(reds[q]), &xs[q * x.c], x.c);
  }
  RIVR_NOINLINE void loop(Block*& cur, Inst*& i, u32 copies, Inst* start) {
    LoopCtx x{};
    u32 lanes = vbytes() / S;
    x.whole = copies && !U.bytes;
    x.step = copies * lanes;
    bool fixed = copies && U.bytes && !(x.step & (x.step - 1)) && x.step >= 2;
    x.counted = fixed && (M.features & FT_CLOOP);
    x.fl = flushAt && copies;
    x.i = i;
    x.lv = x.whole ? vlen(cur) : nullptr;
    x.stepV = x.whole && copies > 1 ? (copies == 2 ? mkW(cur, Op::Add, x.lv, x.lv) : mkW(cur, Op::Shl, x.lv, k(cur, log2u(copies)))) : x.lv;
    // A scalar tail or live-out counter needs the actual number of active lanes.
    Inst* adv = nullptr;
    if (!copies && U.exact && !tail && !ivOut) {
      adv = mkW(cur, Op::VLanes);
      adv->imm = S;
    }
    // realigned loads: the first aligned vector before the loop, only where it runs
    x.b = block();
    x.exit = block();
    x.pre = streams.n || fixed || x.whole || x.fl ? block() : x.b;
    x.outer = x.fl ? block() : nullptr;

    // With no lookahead the rounded end holds even for zero trips. Round
    // both full-vector loops from the same start so their bounds are invariant.
    bool exactEnd = fixed && !tail && !x.counted;
    Block* limit = exactEnd ? cur : x.pre;
    Inst* base = exactEnd ? start : i;
    if (fixed) {
      Inst* rem = mkW(limit, Op::Sub, use(n, limit), base);
      if (tail)
        rem = mkW(x.pre, Op::Sub, rem, k(x.pre, tail));
      if (x.counted) {
        x.trips = mkW(x.pre, Op::ShrL, rem, k(x.pre, __builtin_ctz(x.step)));
        x.zero = k(x.pre, 0);
        x.ki = mkW(x.b, Op::Phi);
      } else {
        x.end = mkW(limit, Op::Add, base, make(limit, Op::And, IT_W, rem, k(limit, -(i64)x.step)));
      }
    }
    // Share the single-vector cleanup loop. Clamp its last start to end - step.
    Inst* last = nullptr;
    if (repeatTail && exactEnd && copies == 1) {
      x.end = make(cur, Op::Select, IT_W, repeatTail, use(n, cur), x.end);
      last = mkW(cur, Op::Sub, x.end, k(cur, x.step));
    }
    Inst* run = exactEnd ? mkW(cur, Op::Ne, i, x.end) : x.whole ? fitsV(cur, i, x.stepV, true)
                                                                : fits(cur, i, x.step, true);
    condbr(cur, run, x.pre, x.exit);
    if (x.whole) {
      Inst* cl = tail ? mkW(x.pre, Op::Add, x.stepV, k(x.pre, tail)) : x.stepV;
      Inst* _h0 = mkW(x.pre, Op::Sub, cl, k(x.pre, 1));
      x.wend = mkW(x.pre, Op::Sub, use(n, x.pre), _h0);
    } else if (x.fl && !x.counted && !x.end) {
      Inst* _h1 = k(x.pre, x.step + tail - 1);
      x.wend = mkW(x.pre, Op::Sub, use(n, x.pre), _h1);
    }
    x.c = copies >= inter ? inter : 1;
    u32 flPer = x.fl ? (copies + x.c - 1) / x.c : 0;
    x.flCombine = x.fl && x.c > 1 && flushAt >= 1024 && flushAt >= x.c * flPer * 16;
    x.steps = x.fl ? flushAt / (x.flCombine ? x.c * flPer : flPer) : 0;
    if (x.fl && !x.steps)
      x.steps = 1;
    x.ovi = x.fl ? mkW(x.outer, Op::Phi) : nullptr;
    x.oki = (x.fl && x.counted) ? mkW(x.outer, Op::Phi) : nullptr;
    if (x.fl) {
      for (u32 q = 0; q < reds.n; q++)
        x.owph.push(mkW(x.outer, Op::Phi));
      for (u32 q = 0; q < inds.n; q++)
        x.odph.push(mkV(x.outer, Op::Phi));
    }
    x.vi = mkW(x.b, Op::Phi);
    Inst* idx = last ? make(x.b, Op::Select, IT_W, mkW(x.b, cmp->op, x.vi, last), x.vi, last) : x.vi;
    curCopies = copies;
    inVecLoop = true;
    for (Stream& s : streams) {
      s.live = s.parts == 1 || (copies >= s.parts && copies % s.parts == 0);
      s.at = nullptr;
      if (!s.live || !s.carry)
        continue;
      if (x.fl)
        x.osphi.push(make(x.outer, Op::Phi, s.ty));
      s.prev = s.phi = make(x.b, Op::Phi, s.ty);
      Inst* _h2 = k(x.pre, vbytes() / laneBytes(s.ty));
      s.init = make(x.pre, Op::VLoad, s.ty, addr(x.pre, s.m, i), _h2);
      s.init->size = (u8)laneBytes(s.ty);
      s.init->aux = 3;
      if (s.m.op)
        s.init->tc = s.m.op->tc;
    }
    if (x.fl)
      setupFlushChunk(x);
    // the accumulators through the loop and its exit, c per reduction:
    // copy j adds to accumulator j % c, those after the first start from
    // the identity
    Inst* zeroVec = x.fl ? splatK(zeroSplat, 0) : nullptr;
    for (Red& r : reds) {
      for (u32 j = 0; j < x.c; j++) {
        x.in.push(x.fl ? (r.accTy ? ident(r) : zeroVec) : j ? ident(r)
                                                            : r.acc);
        x.ph.push(make(x.b, Op::Phi, isVecTy(r.acc->ty) ? aty(r) : r.acc->ty));
        x.acc.push(x.ph.back());
      }
    }
    // fixed width: the induction variables for each copy, copy j < c at j
    // steps from the start, the others c steps after copy j - c
    Vec<Inst*> mul, val;
    Vec<Ind> later;  // partial vectors make their counters' lanes
    if (x.whole && inds.n)
      wholeInductions(x.pre, i, x.lv);
    else if (!U.bytes)
      std::swap(inds, later);
    for (Ind& d : inds) {
      x.din.push(d.cur);
      x.dph.push(mkV(x.b, Op::Phi));
      mul.push(nullptr);
      mul.push(d.step);
      for (u32 j = 2; j <= x.c; j++)
        mul.push(x.whole ? mkV(x.pre, Op::VSplat, mkW(x.pre, Op::Mul, x.lv, k(x.pre, (i64)((u64)coef[d.x->id] * j))))
                         : mkV(G, Op::VSplat, k(G, (i64)((u64)coef[d.x->id] * (lanes * j)))));
    }
    if (!x.fl && x.pre != x.b)
      br(x.pre, x.b);
    if (copies) {
      x.vl = x.whole ? vlen(x.b) : k(x.b, lanes);
      u32 batch = copies;
      deferStores = canDeferLoopStores(copies, batch);
      deferredStores.clear();
      for (u32 j = 0; j < copies; j++) {
        for (u32 q = 0; q < inds.n; q++) {
          Inst* v = !j ? x.dph[q] : j < x.c ? mkV(x.b, Op::Add, x.dph[q], mul[q * (x.c + 1) + j])
                                            : mkV(x.b, Op::Add, val[(j - x.c) * inds.n + q], mul[q * (x.c + 1) + x.c]);
          val.push(v);
          vmap[inds[q].x->id] = v;
        }
        for (u32 q = 0; q < reds.n; q++)
          reds[q].acc = x.acc[q * x.c + j % x.c];
        Inst* cidx = x.whole && j ? mkW(x.b, Op::Add, idx, j == 1 ? x.lv : mkW(x.b, Op::Mul, x.lv, k(x.b, j))) : idx;
        body(x.b, cidx, x.whole ? 0 : (i64)j * lanes, x.vl);
        if (deferStores && (j + 1) % batch == 0) {
          u32 ns = deferredStores.n / batch;
          if (ns > 1 && ns * batch == deferredStores.n) {
            for (u32 s = 0; s < ns; s++)
              for (u32 c = 0; c < batch; c++)
                x.b->insts.push(deferredStores[c * ns + s]);
          } else {
            for (Inst* st : deferredStores)
              x.b->insts.push(st);
          }
          deferredStores.clear();
        }
        for (u32 q = 0; q < reds.n; q++)
          x.acc[q * x.c + j % x.c] = reds[q].acc;
      }
      deferStores = false;
      for (u32 q = 0; q < inds.n; q++)
        inds[q].cur = mkV(x.b, Op::Add, val[(copies - x.c) * inds.n + q], mul[q * (x.c + 1) + x.c]);
    } else {
      for (u32 q = 0; q < reds.n; q++)
        reds[q].acc = x.acc[q];
      for (u32 q = 0; q < inds.n; q++)
        inds[q].cur = x.dph[q];
      Inst* kt = tail ? k(x.b, tail) : nullptr;
      Inst* end = use(n, x.b);
      if (tail)
        end = mkW(x.b, Op::Sub, end, kt);
      x.vl = mkW(x.b, Op::VLen, make(x.b, Op::Sub, IT_W, end, x.vi));
      x.vl->imm = S;
      body(x.b, x.vi, 0, x.vl);
      for (u32 q = 0; q < reds.n; q++)
        x.acc[q] = reds[q].acc;
    }
    x.vi1 = mkW(x.b, Op::Add, idx, x.whole ? x.stepV : copies ? k(x.b, x.step)
                                                   : adv      ? adv
                                                              : x.vl);
    if (x.counted)
      x.ki1 = mkW(x.b, Op::Add, x.ki, k(x.b, 1));
    // Strip-mined narrow sums: single-branch inner loop, flush once per outer chunk.
    x.wred = x.whole && !x.fl && reds.n;
    if (x.fl) {
      emitFlushEpilogue(x);
    } else {
      Block* lxit = x.wred ? block() : x.exit;
      latchBr(x.b, x.b, lxit, x.counted, x.end != nullptr, x.ki, x.zero, x.ki1, x.trips, x.vi1, x.end ? x.end : x.wend, x.step);
      addArg(x.vi, i);
      addArg(x.vi, x.vi1);
      for (Stream& s : streams)
        if (s.live && s.carry) {
          addArg(s.phi, s.init);
          addArg(s.phi, s.prev);
        }
      if (x.wred)
        emitWredEpilogue(lxit, x.exit, x.acc, x.c, x.lv, x.vi1, i, x.wout);
    }
    Inst* e = exactEnd ? x.end : mkW(x.exit, Op::Phi, i, x.vi1);
    wireLoopExitPhis(x);
    if (x.whole && inds.n)
      std::swap(aff, wholeAff);
    else if (!U.bytes)
      std::swap(inds, later);
    inVecLoop = false;
    cur = x.exit;
    i = e;
  }

  bool hasStores() const {
    for (const Mem& m : mem)
      if (m.op->op == Op::Store)
        return true;
    return false;
  }
  // A single independent stream of outputs can overwrite its last lanes
  // with the same values. Dynamic alias checks refine this in checks().
  bool canRepeatTail() const {
    if (!U.bytes || U.align || U.partial || U.unpack || reverse || tail || groups.n || inds.n || reds.n || ivLane ||
        ralOk || mixed || isVecFloat(lane) || M.size || (M.features & FT_CLOOP) ||
        (i0->op == Op::Const && n->op == Op::Const))
      return false;
    const Mem* store = nullptr;
    for (const Mem& m : mem) {
      if (m.st != 1 || m.rev)
        return false;
      if (m.op->op == Op::Store) {
        if (store)
          return false;
        store = &m;
      }
    }
    // Avoid the extra guards and index selection for plain fills and copies.
    if (!store || mem.n == 1 || store->op->args[1]->op == Op::Load)
      return false;
    for (const Mem& m : mem)
      if (m.op->op == Op::Load && sameBase(*store, m))
        return false;
    return true;
  }
  // masked 64-byte ZMM stores stall on short tails; keep masked partial tail
  // for read-only / scalable loops
  bool usePartial() const {
    return (!reverse || blocks) && U.partial && (!vbytes() || (!reds.n && !(vbytes() >= 64 && hasStores() && S >= 4))) && !anyPerm();
  }
  // single half-width (256-bit YMM) epilogue step for wide AVX-512 store loops
  RIVR_NOINLINE bool useHalf() const {
    if (!(vbytes() >= 64 && !reverse && !usePartial() && hasStores() && S >= 4 && !reds.n && !anyPerm() && !streams.n && !inds.n && !tail))
      return false;
    if (vbytes() / S < 4)
      return false;
    for (const Mem& m : mem) {
      Inst* v = m.op->op == Op::Store ? m.op->args[1] : m.op;
      if (m.st != 1 || m.sz != S || laneBytes(vty(v)) != S)
        return false;
    }
    return true;
  }

  // the vector loops from G and cur (peeled: from H's counter), ending in a
  // branch to after; returns the index there, result the reductions
  RIVR_NOINLINE Inst* vectors(Block*& cur, bool pl, Block* after, Vec<Inst*>& result) {
    Inst *i = pl ? iv : use(i0, G), *iStart = i;
    openStreams(i);
    // accumulators: lanes from the identity (fixed width, whole scalable
    // vectors), or the initial word (ordered float sums)
    bool dep = hasDep(), vred = false, scalarRed = false;
    for (Red& r : reds) {
      bool vr = U.bytes || flushAt || dep || !isFloat(r) || M.assoc || r.minMax();
      vred |= vr;
      scalarRed |= !vr;
      r.acc = vr ? ident(r) : use(r.phi->args[1 - pb], G);
      r.wide = pl ? r.phi : use(r.phi->args[1 - pb], cur);
    }
    if (U.bytes && inds.n)
      inductions(i);
    else if (flushAt)
      inds.clear();
    // scalable: whole vectors when accumulating in lanes or 2x unrolled on
    // single-group units (SVE), then partial vectors for the tail
    if (!U.bytes) {
      bool knownSc = false;
      u64 remSc = 0;
      u64 tr;
      if (!pl && trips(tr)) {
        knownSc = true;
        remSc = tr > tail ? tr - tail : 0;
      }
      // at most two straight-line steps of the lanes that every register of the unit holds
      const u64 minLanes = U.minBytes / S;
      if (knownSc && remSc > 0 && remSc <= 2 * minLanes && !tail && !inds.n && !streams.n && !dep &&
          !scalarRed && !flushAt && !anyPerm()) {
        curCopies = 0;
        for (Red& r : reds)
          r.acc = r.wide;
        for (u64 n; remSc; remSc -= n) {
          n = std::min(remSc, minLanes);
          Inst* vl = mkW(cur, Op::VLen, k(cur, (i64)n));
          vl->imm = S;
          vl->aux = 1;
          body(cur, i, 0, vl);
          i = mkW(cur, Op::Add, i, k(cur, (i64)n));
        }
      } else {
        bool unrolled = U.exact && !M.size && M.level >= 2 && !flushAt && !dep && !scalarRed && regNeed + reds.n + 4 <= U.regs;
        if (unrolled)
          loop(cur, i, 2, i);
        if (anyPerm()) {
          loop(cur, i, 1, i);
        } else {
          if (!unrolled && (flushAt || dep || vred))
            loop(cur, i, 1, i);
          loop(cur, i, 0, i);
        }
      }
    } else {
      bool knownTrips = false;
      u64 remTrips = 0;
      u64 tr;
      if (!pl && trips(tr)) {
        knownTrips = true;
        remTrips = tr > tail ? tr - tail : 0;
      }
      u32 lanes = vbytes() / S;
      bool peeled = false;
      auto emitStep = [&](u32 copies) {
        u32 step = copies * lanes;
        if (knownTrips && (!streams.n || ralAll) && !flushAt) {
          if (remTrips < step)
            return;
          if (remTrips < 2 * (u64)step) {
            curCopies = copies;
            u32 c = copies >= inter ? inter : 1;
            Vec<Inst*> acc;
            for (Red& r : reds)
              for (u32 j = 0; j < c; j++)
                acc.push(j ? ident(r) : r.acc);
            Inst* vl = k(cur, lanes);
            for (u32 j = 0; j < copies; j++) {
              for (u32 q = 0; q < inds.n; q++)
                vmap[inds[q].x->id] = inds[q].cur;
              for (u32 q = 0; q < reds.n; q++)
                reds[q].acc = acc[q * c + j % c];
              body(cur, i, (i64)j * lanes, vl);
              for (u32 q = 0; q < reds.n; q++)
                acc[q * c + j % c] = reds[q].acc;
              for (u32 q = 0; q < inds.n; q++)
                inds[q].cur = mkV(cur, Op::Add, inds[q].cur, inds[q].step);
            }
            for (u32 q = 0; q < reds.n; q++)
              reds[q].acc = pairTree(cur, comb(reds[q]), &acc[q * c], c);
            i = mkW(cur, Op::Add, i, k(cur, step));
            remTrips -= step;
            return;
          }
          remTrips %= step;
        }
        loop(cur, i, copies, peeled ? i : iStart);
      };
      auto once = [&](u32 step) {
        Block *t = block(), *exit = block();
        condbr(cur, fits(cur, i, step, true), t, exit);
        curCopies = 0;
        body(t, i, 0, k(t, step));
        Inst* ni = mkW(t, Op::Add, i, k(t, step));
        br(t, exit);
        Inst* e = mkW(exit, Op::Phi);
        addArg(e, i);
        addArg(e, ni);
        i = e;
        cur = exit;
      };
      u32 unroll = 4;
      // the counter's test and the latencies are little of a long step, not
      // the structures its copies load one by one instead of together
      u32 share = 1;
      for (u32 j = 0; j < mem.n; j++)
        if (grp[j] != ~0u && mem[j].op->op == Op::Load && segParts(j) <= unroll)
          share = std::max(share, segParts(j));
      // without a reduction to split, a step storing a cache line: longer ones
      // save little of the counter and lose where the data come from the L2 cache
      if (vbytes() >= 32 && !reds.n) {
        u32 least = CACHE_LINE;
        for (const Mem& m : mem)
          if (m.op->op == Op::Store)
            least = std::min(least, m.sz);
        while (unroll > std::max(2u, share) && unroll / 2 * lanes * least >= CACHE_LINE)
          unroll /= 2;
      }
      while (unroll > share && cost * unroll > UNROLL_COST)
        unroll /= 2;
      if (useHalf() && !pl && !knownTrips && !halfPeelBaseInLoop) {
        u32 sm = ~0u;
        for (u32 j = 0; j < mem.n; j++)
          if (mem[j].op->op == Op::Store) {
            sm = j;
            break;
          }
        if (sm != ~0u) {
          Block *t = block(), *exit = block();
          Inst* a = addr(cur, mem[sm], i);
          Inst* _h0 = k(cur, vbytes() / 2);
          Inst* half = mkW(cur, Op::Eq, make(cur, Op::And, IT_W, a, k(cur, vbytes() - 1)), _h0);
          Inst* cond = mkW(cur, Op::And, fits(cur, i, unroll * lanes + lanes / 2, true), half);
          condbr(cur, cond, t, exit);
          curCopies = 0;
          body(t, i, 0, k(t, lanes / 2));
          for (Inst* x : t->insts)
            x->guess |= x->op == Op::VLoad || x->op == Op::VStore;
          Inst* ni = mkW(t, Op::Add, i, k(t, lanes / 2));
          br(t, exit);
          Inst* e = mkW(exit, Op::Phi);
          addArg(e, i);
          addArg(e, ni);
          i = e;
          cur = exit;
          peeled = true;
        }
      }
      if (unroll > 1)
        emitStep(unroll);
      if (cleanup) {
        condbr(cur, mkW(cur, Op::Ne, i, use(n, cur)), cleanup, X);
        cur = cleanup;
      }
      if (!knownTrips && unroll == 2 && !repeatTail && !reds.n && !streams.n && !inds.n && !tail)
        once(lanes);
      else
        emitStep(1);
      if (usePartial()) {
        if (!knownTrips || remTrips) {
          Block *t = block(), *exit = block();
          condbr(cur, fits(cur, i, 0), t, exit);
          Inst* kt = tail ? k(t, tail) : nullptr;
          Inst* end = use(n, t);
          if (tail)
            end = mkW(t, Op::Sub, end, kt);
          Inst* vl = mkW(t, Op::VLen, knownTrips ? k(t, (i64)remTrips) : make(t, Op::Sub, IT_W, end, i));
          vl->imm = S;
          vl->aux = 1;  // rem < lanes guaranteed after the 1x loop
          for (Ind& d : inds)
            vmap[d.x->id] = d.cur;
          curCopies = 0;
          body(t, i, 0, vl);
          br(t, exit);
          cur = exit;
          // with a tail or live-out counter, track the end index past the partial vector
          if (tail || ivOut) {
            Inst* e = mkW(exit, Op::Phi);
            addArg(e, i);
            addArg(e, end);
            i = e;
          }
        }
      } else if (useHalf()) {
        if (!knownTrips || remTrips >= lanes / 2)
          once(lanes / 2);
      }
    }
    // reductions combine the lanes and the initial value there
    Inst* total = nullptr;
    for (Red& r : reds) {
      Inst* v = r.acc;
      if (U.bytes) {
        if (r.dep != ~0u) {
          if (!total)
            total = mkW(cur, Op::Sub, i, iStart);
          Inst* sp = lanes(cur, r.acc, Op::Add, false);
          Inst* sw = weightedLanes(cur, reds[r.dep].acc, r.pre);
          Inst* ta = mkW(cur, Op::Mul, total, reds[r.dep].wide);
          Inst* tp = mkW(cur, Op::Mul, sp, k(cur, vbytes() / S));
          Inst* _h1 = make(cur, Op::Add, IT_W, tp, sw);
          v = mkW(cur, Op::Add, make(cur, Op::Add, IT_W, r.wide, ta), _h1);
        } else if (flushAt) {
          v = r.wide;
        } else {
          v = dotOnly() ? r.acc : lanes(cur, r);
          if (!isFloat(r) || r.minMax() || r.wide->op != Op::Const || r.wide->imm)
            v = join(cur, r, isFloat(r) ? r.phi->ty : (u8)IT_W, r.wide, v);
          // an integer extreme only where a vector step ran (the lanes' start is no
          // identity of every word)
          if (!isFloat(r) && r.minMax())
            v = make(cur, Op::Select, IT_W, mkW(cur, Op::Ne, i, iStart), v, r.wide);
        }
      }
      if (r.ext) {
        v = mkW(cur, r.ext->op, v);
        v->imm = r.ext->imm;
      }
      result.push(v);
    }
    br(cur, after);
    return i;
  }

  // constants of the loop used after it: the vector loops may leave past
  // H, so they move to the preheader, which dominates every exit
  RIVR_NOINLINE void constsOut() {
    for (u32 q = 0; q <= R.n; q++) {
      Block* b = q ? R[q - 1] : H;
      for (u32 j = 0; j < b->insts.n;) {
        Inst* x = b->insts[j];
        bool out = false;
        if (!x->dead && constLike(x))
          for (Inst* u : x->users)
            out |= !dbg(u) && !inLoop(u);
        if (!out) {
          j++;
          continue;
        }
        b->insts.erase(j);
        P->insts.insert(P->insts.n - 1, x);
        x->bb = P;
      }
    }
  }
  RIVR_NOINLINE void transform() {
    loc = H->term()->loc;
    if (useHalf()) {
      for (u32 j = 0; j < mem.n; j++)
        if (mem[j].op->op == Op::Store) {
          if (mem[j].base->op == Op::Load)
            halfPeelBaseInLoop = otherLoop(f, mem[j].base->bb, nullptr, &loops);
          break;
        }
    }
    preheader();
    pb = H->preds[0] == L ? 0 : 1;
    P = H->preds[1 - pb];
    i0 = iv->args[1 - pb];
    if (headerHoist.n) {
      for (Block* hb : {H, E})
        for (u32 j = 0; j < hb->insts.n;) {
          Inst* x = hb->insts[j];
          if (!isHoisted(x)) {
            j++;
            continue;
          }
          hb->insts.erase(j);
          P->insts.insert(P->insts.n - 1, x);
          x->bb = P;
        }
      headerHoist.clear();
    }
    vmap.resize(f->nextId);
    whole.resize(mem.n);
    packed.resize(mem.n * S);
    splats.resize(f->nextId);
    divisors.resize(f->nextId);
    masks.resize(f->nextId);
    nvec.resize(f->nextId);
    nhalf.resize(f->nextId);
    inG.resize(f->nextId);
    bmask.resize(R.n);
    emask.resize(eoff.back());
    sval.resize(mem.n);
    // Keep a shared exit when there are no runtime alias checks to bypass.
    bool repeat = canRepeatTail();
    if (repeat && nchecks && !ivOut)
      cleanup = block();
    bool halfExact = !tail && useHalf() && rolled % (vbytes() / S / 2) == 0;
    bool phis = false;
    for (Inst* x : X->insts)
      phis |= !x->dead && x->op == Op::Phi;
    if ((cleanup || usePartial() || halfExact) && (X->preds.n != 1 || phis)) {
      Vec<u32> ks;
      for (u32 k = 0; k < X->preds.n; k++)
        if (X->preds[k] == H)
          ks.push(k);
      X = splitEdges(M, f, X, ks, nullptr, loc);
    }
    constsOut();
    G = block();
    Vec<Inst*> unsafe;
    Inst* minEnd = nullptr;
    // Test the first vector's last index in the entry guard when it cannot wrap,
    // for sums too: no lanes to add up where the scalar loop does all.
    if (u32 lanes = vbytes() / S; lanes && !cmp->imm && i0->op == Op::Const &&
                                  (repeat ? nchecks && cmp->op == Op::LtS : reds.n && !tail && n->op != Op::Const && i0->imm >= 0) &&
                                  i0->imm <= (INT64_MAX >> (64 - M.wordBits)) - (lanes - 1))
      minEnd = k(G, i0->imm + (lanes - 1));
    if (repeat) {
      u32 lanes = vbytes() / S;
      Block* b = cleanup ? cleanup : G;
      repeatTail = minEnd ? k(b, 1) : fits(b, use(i0, b), lanes, true);
    }
    checks(true, unsafe);
    Block *cur = block(), *start = cur, *GC = G;
    // the vector loops do not tell what the loop's variables are
    for (Inst* x : seq)
      if (dbg(x) && !x->dead)
        f->emitAt(start, start->insts.n, Op::DbgValue, IT_VOID, x->loc)->imm = x->imm;
    // peeling: the vector loops start where H's counter reached an aligned
    // address, their splats in a block of their own, not live in H's loop;
    // when i0 <= n is not yet known, GC checks it before entering G's splats
    bool pl = peel != ~0u;
    bool known = i0->op == Op::Const && i0->imm == 0 && cmp->op == Op::LtU;
    bool ordered = pl || (known && !minEnd);
    if (pl || !ordered)
      G = block();
    // the scalar loop finishes fixed width loops, partial vectors / exact tails the others
    Block* after = (usePartial() && !tail) || (halfExact && !pl) ? X : H;
    Vec<Inst*> result;
    ral = ralAll;
    Inst* i = vectors(cur, pl, after, result);
    ral = false;
    // alignOpt: arrays not congruent run unaligned vector loops (from GU)
    // instead of the scalar loop; they need the scalar loop after them.
    // Realignment: peeled vector loops that realign the loads (ra)
    Block* GU = nullptr;
    Inst* ui = nullptr;
    Vec<Inst*> uresult;
    bool ra = pl && ralOk && unsafe.n > nld && after == H && !U.ralSad;
    bool alt = ra || (pl && U.alignOpt && unsafe.n > nov && after == H);
    if (alt) {
      Block *GA = G, *us = block(), *uc = us;
      vmap.fill(nullptr);
      splats.fill(nullptr);
      nvec.fill(nullptr);
      divisors.fill(nullptr);
      inG.fill(nullptr);
      signSplat = zeroSplat = oneSplat = nullptr;
      dotSign = nullptr;
      for (Group& g : groups)
        g.dotVec = g.dotOffVec = nullptr;
      for (auto& row : fieldMask)
        for (Inst*& m : row)
          m = nullptr;
      maskSplats.clear();
      ctlInst.fill(nullptr);
      for (Ind& d : inds)
        d.step = nullptr;
      unal = !ra;
      ral = ra;
      G = GU = block();
      ui = vectors(uc, ra, after, uresult);
      unal = ral = false;
      streams.clear();
      br(GU, us);
      G = GA;
    }

    // the guard enters the vector loops, or the scalar one if a check fails
    Inst* pt = P->term();
    for (u32 j = 0; j < countof(pt->tgt); j++)
      if (pt->tgt[j] == H)
        pt->tgt[j] = GC;
    for (Block*& s : P->succs)
      if (s == H)
        s = GC;
    GC->preds.push(P);
    for (Block*& p : H->preds)
      if (p == P)
        p = GC;
    GC->succs.push(H);
    // ra: the loads' alignment after the peel chooses between the peeled loops
    Inst* any = nullptr;
    for (u32 j = 0; j < (ra ? nld : unsafe.n); j++)
      any = any ? mkW(GC, Op::Or, any, unsafe[j]) : unsafe[j];
    if (pl) {
      // peeling for alignment (Bik, Girkar, Grey and Tian, IJPP 2002): H enters the vector loops at an aligned mem[peel], never after a failed check
      Inst* want = any ? mkW(GC, Op::Mul, any, k(GC, U.align)) : k(GC, 0);
      // not congruent but free of overlap (alt): the unaligned vector loops
      Inst *ov = nullptr, *na = nullptr;
      for (u32 j = 0; alt && !ra && j < unsafe.n; j++) {
        Inst*& a = j < nov ? ov : na;
        a = a ? mkW(GC, Op::Or, a, unsafe[j]) : unsafe[j];
      }
      if (ov)
        na = mkW(GC, Op::And, na, make(GC, Op::Xor, IT_W, ov, k(GC, 1)));
      if (na && !known) {
        Inst* _h0 = use(n, GC);
        na = mkW(GC, Op::And, na, make(GC, cmp->op, IT_W, use(i0, GC), _h0));
      }
      Inst* gb = make(GC, na ? Op::CondBr : Op::Br, IT_VOID, na);
      gb->tgt[0] = na ? GU : H;
      if (na) {
        gb->tgt[1] = H;
        GC->succs.insert(0, GU);
        GU->preds.push(GC);
      }
      br(G, start);
      Block *H2 = block(), *D = block();
      u32 p = 0;
      while (p < H->insts.n && H->insts[p]->op == Op::Phi)
        p++;
      for (u32 j = p; j < H->insts.n; j++) {
        H->insts[j]->bb = H2;
        H2->insts.push(H->insts[j]);
      }
      while (H->insts.n > p)
        H->insts.pop();
      for (Block* s : H->succs) {
        H2->succs.push(s);
        for (Block*& q : s->preds)
          if (q == H)
            q = H2;
      }
      H->succs.clear();
      Inst* _h1 = k(H, U.align - 1);
      Inst* m = mkW(H, Op::And, addr(H, mem[peel], iv), _h1);
      condbr(H, mkW(H, Op::Eq, m, want), D, H2);
      Block* Q = ra ? block() : G;
      condbr(D, fits(D, iv, vbytes() / S), Q, H2);
      // the loads realign unless aligned where the vector loops start
      Inst* soft = nullptr;
      for (u32 j = 0; ra && j < ldChk.n; j++) {
        Inst* _h2 = k(Q, 0);
        Inst* _h3 = k(Q, U.align - 1);
        Inst* c = mkW(Q, Op::Ne, make(Q, Op::And, IT_W, addr(Q, mem[ldChk[j]], iv), _h3), _h2);
        soft = soft ? mkW(Q, Op::Or, soft, c) : c;
      }
      if (ra)
        condbr(Q, soft, GU, G);
    } else if (!ordered) {
      if (any) {
        Block* G2 = block();
        Inst* gb = make(GC, Op::CondBr, IT_VOID, any);
        gb->tgt[0] = H;
        gb->tgt[1] = G2;
        gb->aux = 1 + 50;
        GC->succs.push(G2);
        G2->preds.push(GC);
        Inst* _h4 = use(n, G2);
        Inst* lt = mkW(G2, cmp->op, minEnd ? minEnd : use(i0, G2), _h4);
        Inst* gb2 = make(G2, Op::CondBr, IT_VOID, lt);
        gb2->tgt[0] = G;
        gb2->tgt[1] = H;
        G2->succs.push(G);
        G2->succs.push(H);
        G->preds.push(G2);
        u32 hk = 0;
        while (H->preds[hk] != GC)
          hk++;
        H->preds.insert(hk + 1, G2);
        for (Inst* ph : H->insts)
          if (!ph->dead && ph->op == Op::Phi) {
            Inst* v = ph->args[hk];
            ph->args.insert(hk + 1, v);
            v->users.push(ph);
          }
      } else {
        Inst* _h5 = use(n, GC);
        Inst* lt = mkW(GC, cmp->op, minEnd ? minEnd : use(i0, GC), _h5);
        Inst* gb = make(GC, Op::CondBr, IT_VOID, lt);
        gb->tgt[0] = G;
        gb->tgt[1] = H;
        GC->succs.insert(0, G);
        G->preds.push(GC);
      }
      br(G, start);
    } else if (any) {
      Inst* gb = make(G, Op::CondBr, IT_VOID, any);
      gb->tgt[0] = H;
      gb->tgt[1] = start;
      gb->aux = 1 + 50;
      G->succs.push(start);
      start->preds.push(G);
    } else {
      removeEdge(f, G, H);
      br(G, start);
    }
    // the scalar remainder continues from the vector loops' index and
    // reductions; past the loop, a reduction's users take it from both ways
    if (after == H) {
      H->rem = true;
      for (Block* b : R)
        b->rem = true;
      addArg(iv, i);
      for (u32 j = 0; j < reds.n; j++)
        addArg(reds[j].phi, result[j]);
      if (alt) {
        addArg(iv, ui);
        for (u32 j = 0; j < reds.n; j++)
          addArg(reds[j].phi, uresult[j]);
      }
      return;
    }
    auto wireOut = [&](Inst* r, Inst* val) {
      Vec<Inst*> out;
      bool realOut = false;
      for (Inst* u : r->users)
        if (!inLoop(u)) {
          realOut |= u->op != Op::DbgValue;
          out.push(u);
        }
      if (!realOut) {
        for (Inst* u : out)
          dropArgs(u);
        return;
      }
      Inst* p = make(X, Op::Phi, r->ty);
      X->insts.pop();
      X->insts.insert(0, p);
      for (Block* q : X->preds)
        addArg(p, q == cur ? val : r);
      for (Inst* u : out)
        for (Inst*& a : u->args)
          if (a == r) {
            a = p;
            removeUser(r, u);
            p->users.push(u);
          }
    };
    for (u32 j = 0; j < reds.n; j++)
      wireOut(reds[j].phi, result[j]);
    if (ivOut)
      wireOut(iv, i);
  }
};

// A search loop whose iterations leave on conditions, like
//   while a[i] != 0 && a[i] == b[i] { i += 1 }
// a chain of blocks that each exit on a condition, with loads of base +
// i * S, lane operations, equality compares and bounds i < n: a vector loop
// goes ahead of it while every lane of every condition continues; at a
// lane that stops, the original loop runs from that lane's index and
// leaves; where a vector is not safe it runs one iteration and returns.
// The original loop normally runs the first iteration, so all loads of the
// previous index happened (or were read by a vector): vector loads within
// the page of that element cannot fault where the scalar loop does not.
// Lanes past the exit only read memory of a page already read. Partial
// units with first-faulting loads (SVE ldff1, RVV vle*ff) need that only
// for the first lane; the vector covers the lanes all loads read. Their
// vector attempts cost more (words from lanes): scalar steps first (rent).
struct EarlyExit : VecBase {
  Vec<Block*> chain;
  Vec<u8> in;
  Inst* bound = nullptr;
  struct Mem {
    Inst* op;
    Inst* base;
    i64 disp;
  };
  Vec<Mem> mem;
  IdVec<Inst*> inP;
  IdVec<u8> mask;                // by id: a compare or logic of compares, its lanes all ones or zero
  static const u32 PAGE = 4096;  // the smallest page of every target

  bool ff;     // first-faulting loads: lane 0 safe is enough
  u32 nl = 0;  // lanes of the narrower vectors being emitted (VecUnit::entry), 0 the unit's
  Opt& o;      // for its SSA repair
  EarlyExit(Opt& op, IRModule& m, IRFunc* fn) : VecBase(m, fn), ff(m.vec.partial && m.vec.ff), o(op) {}

  bool inLoop(Inst* x) override { return x->bb->id < in.n && in[x->bb->id]; }
  bool invariant(Inst* x) { return !inLoop(x) || constLike(x); }

  RIVR_NOINLINE bool address(Inst* a, Inst*& base, i64& disp) {
    disp = 0;
    stripDisp(a, disp);
    if (a->op != Op::Add || !inLoop(a))
      return false;
    for (u32 k = 0; k < 2; k++) {
      Inst *t = a->args[k], *b = a->args[1 - k], *i = t;
      if (S != 1) {
        if (t->op != Op::Shl || !isC(t->args[1]) || (u64)t->args[1]->imm >= 64 || (1ull << t->args[1]->imm) != S)
          continue;
        i = t->args[0];
      }
      // the index i + c, c elements on
      Inst* at = i;
      if (i->op == Op::Add && inLoop(i) && i->args[0] == iv && isC(i->args[1]))
        i = iv;
      if (i != iv || !invariant(b))
        continue;
      if (at != iv)
        disp = (i64)((u64)disp + (u64)at->args[1]->imm * S);
      role[a->id] = 2;
      if (t != iv && t != inc)
        role[t->id] = 2;
      if (at != iv && at != inc)
        role[at->id] = 2;
      base = b;
      return true;
    }
    return false;
  }

  // integer lanes: sums, logic, compares and extensions; float lanes: compares
  // and the logic of their masks
  RIVR_NOINLINE bool laneOp(Inst* x) {
    u32 c = caps();
    bool fl = isVecFloat(lane);
    switch (x->op) {
    case Op::Add:
    case Op::Sub:
    case Op::Neg: return !fl && x->ty == IT_W && (c & VC_ADD);
    case Op::And:
    case Op::Or:
    case Op::Xor:
    case Op::Not: return x->ty == IT_W && (c & VC_LOGIC);
    case Op::Eq:
    case Op::Ne: return !fl && cmpFits(x) && (c & VC_CMP) && (c & VC_LOGIC);
    case Op::LtS:
    case Op::LeS:
    case Op::LtU:
    case Op::LeU: return !fl && cmpFits(x) && (c & VC_LT) && (c & VC_LOGIC);
    case Op::FEq:
    case Op::FNe:
    case Op::FLt:
    case Op::FLe:
      return fl && x->args[0]->ty == laneTy(lane) && x->args[1]->ty == laneTy(lane) && (c & VC_CMP) && (c & VC_LT) &&
             (c & VC_LOGIC);
    case Op::SExt:
    case Op::ZExt: return !fl && x->imm >= 8 * S;
    default: return false;
    }
  }
  bool laneValue(Inst* x) { return inLoop(x) && (role[x->id] == 1 || x->op == Op::Load); }
  bool operand(Inst* x) { return laneValue(x) || (invariant(x) && !role[x->id] && x != iv); }

  RIVR_NOINLINE bool analyze(Block* h) {
    if ((strict() && !U.alignSearch) || (!ff && !U.bytes))
      return false;
    CountedLoop cl;
    if (!irMatchSingleLatch(f, h, cl, false) || cl.L == h)
      return false;
    H = cl.H;
    L = cl.L;
    Vec<Block*> loopBlocks;
    irLoopBody(f, H, L, in, &loopBlocks);
    if (loopBlocks.n > 9)
      return false;
    for (Block* p : H->preds)
      if (p != L && in[p->id])
        return false;
    // a chain from H to L, each block leaving the loop or going on
    for (Block* b = H;;) {
      if (chain.n > 8)
        return false;
      chain.push(b);
      Inst* t = b->term();
      if (!t)
        return false;
      if (b == L && t->op == Op::Br && t->tgt[0] == H)
        break;
      if (t->op != Op::CondBr)
        return false;
      u32 k = in[t->tgt[0]->id] ? 0 : 1;
      Block* next = t->tgt[k];
      if (!in[next->id] || in[t->tgt[1 - k]->id])
        return false;
      // a latch that leaves or goes on: transform() gives the way back a block
      if (b == L)
        break;
      if (next == H || next->preds.n != 1)
        return false;
      b = next;
    }
    if (loopBlocks.n != chain.n)
      return false;
    for (Inst* x : H->insts) {
      if (x->dead || x->op != Op::Phi)
        continue;
      if (iv || x->ty != IT_W)
        return false;
      iv = x;
    }
    if (!iv)
      return false;
    inc = iv->args[cl.lk];
    AddRec r;
    if (!inLoop(inc) || !addRec(iv, inc, r) || !r.konst() || r.step->imm != 1)
      return false;
    role.assign(f->nextId, 0);
    mask.assign(f->nextId, 0);
    role[inc->id] = 3;
    // loads fix the lane size
    for (Block* b : chain)
      for (Inst* x : b->insts) {
        if (x->dead)
          continue;
        if (x->op == Op::Phi && x != iv)
          return false;
        if (x->op == Op::Store || isMemEffect(x->op) || x->op == Op::VLoad || x->op == Op::VStore)
          return false;
        if (x->op != Op::Load)
          continue;
        if (x->vol || x->aux == 1)
          return false;
        // integers, or f32 and f64 elements compared in float lanes
        bool flt = x->ty == IT_F32 || x->ty == IT_F64;
        if ((x->ty != IT_W && !flt) || (!flt && x->size > M.wordBits / 8) || (S && (x->size != S || isVecFloat(lane) != flt)))
          return false;
        S = x->size;
        lane = Vectorizer::laneType(S);
        if (flt)
          lane = S == 4 ? (u8)IT_VF32 : (u8)IT_VF64;
        if ((U.bytes && U.bytes < 2 * S) || !(caps() & VC_CMP))
          return false;
        Mem a{x, nullptr, 0};
        if (!address(x->args[0], a.base, a.disp))
          return false;
        u64 vw = U.bytes ? U.bytes : 16u;
        if (a.base->op == Op::Global && M.globals[(u32)a.base->imm].sect == Global::RODATA && a.disp >= 0 &&
            (u64)a.disp + vw > M.globals[(u32)a.base->imm].data.n)
          return false;
        if (a.base->op == Op::Slot && a.disp >= 0 && (u64)a.disp + vw > f->slots[(u32)a.base->imm].size)
          return false;
        mem.push(a);
      }
    if (!mem.n)
      return false;
    for (Block* b : chain)
      for (Inst* x : b->insts) {
        if (x->dead || x == iv || role[x->id] || x->op == Op::DbgValue || constLike(x) || x->op == Op::Load)
          continue;
        if (x == b->term())
          continue;
        // i < n against an invariant n: a bound, checked for the whole vector
        // first-faulting units take the lanes below one bound
        if ((x->op == Op::LtS || x->op == Op::LtU) && x->args[0] == iv && invariant(x->args[1])) {
          if (ff && bound)
            return false;
          bound = x;
          role[x->id] = 4;
          continue;
        }
        if (!laneOp(x))
          return false;
        role[x->id] = 1;
      }
    // operands within roles; conditions are compares or bounds
    bool hasCond = false;
    for (Block* b : chain)
      for (Inst* x : b->insts) {
        if (x->dead || x->op == Op::DbgValue)
          continue;
        if (role[x->id] == 1) {
          // a compare is 0 or 1 as a word, all ones or zero in its lanes:
          // masks combine with masks only, never with numbers
          u32 masks = 0;
          for (Inst* a : x->args) {
            if (!operand(a))
              return false;
            masks += mask[a->id];
          }
          bool logic = x->op == Op::And || x->op == Op::Or || x->op == Op::Xor;
          if (masks && !(logic && masks == x->args.n) && x->op != Op::SExt && x->op != Op::ZExt)
            return false;
          mask[x->id] = isCmp(x->op) || isFCmp(x->op) || masks;
        }
        for (Inst* u : x->users) {
          if (u->op == Op::DbgValue || !inLoop(u))
            continue;
          if (x == iv) {
            if (u != inc && role[u->id] != 2 && role[u->id] != 4)
              return false;
            continue;
          }
          if (role[x->id] == 2 && u->op != Op::Load && role[u->id] != 2)
            return false;
          if ((role[x->id] == 1 || x->op == Op::Load) && role[u->id] != 1 && u->op != Op::CondBr)
            return false;
          if (role[x->id] == 4 && u->op != Op::CondBr)
            return false;
        }
        if (x->op == Op::CondBr) {
          Inst* c = x->args[0];
          if (!inLoop(c) || (role[c->id] != 4 && !mask[c->id]))
            return false;
          if (role[c->id] == 4 && !in[x->tgt[0]->id])
            return false;
          if (mask[c->id])
            hasCond = true;
        }
      }
    if (!hasCond || !pays())
      return false;
    // units that load only aligned vectors: every array congruent to the
    // aligned one, misaligned indexes run scalar steps up to it
    if (strict()) {
      i32 al = alignedMem();
      if (al < 0)
        return false;
      for (const Mem& m : mem)
        if (m.base != mem[al].base || ((u64)m.disp - (u64)mem[al].disp) % U.align)
          return false;
    }
    // vector registers: the peak of lane values live in body order (the
    // loads first with first-faulting loads), the splats throughout, the continue
    // mask and two temporaries
    Vec<Inst*> order;
    for (u32 pass = ff ? 0 : 1; pass < 2; pass++)
      for (Block* b : chain)
        for (Inst* x : b->insts)
          if (!x->dead && x->op != Op::DbgValue && (!ff || (x->op == Op::Load) == !pass))
            order.push(x);
    IdVec<u32> last;
    last.resize(f->nextId);
    IdVec<u8> inv;
    inv.resize(f->nextId);
    u32 nsplat = 0, live = 0, peak = 0;
    bool needSign = false;
    for (u32 j = 0; j < order.n; j++) {
      Inst* x = order[j];
      if (role[x->id] == 1 && (x->op == Op::LtU || x->op == Op::LeU))
        needSign = true;
      for (Inst* y : x->args) {
        if (laneValue(y))
          last[y->id] = j;
        else if (role[x->id] == 1 && !inv[y->id]) {
          inv[y->id] = 1;
          nsplat++;
        }
      }
    }
    nsplat += needSign;
    for (u32 j = 0; j < order.n; j++) {
      Inst* x = order[j];
      if (laneValue(x))
        live++;
      if (live > peak)
        peak = live;
      for (Inst* y : x->args)
        if (laneValue(y) && last[y->id] == j) {
          live--;
          last[y->id] = ~0u;
        }
    }
    return peak + nsplat + 3 <= U.regs && !recentlyStored();
  }

  // the vector loops' size: not for cold code, nor where a constant bound ends within a vector
  bool pays() const {
    Inst* n = bound ? bound->args[1] : nullptr;
    return !f->cold && (!n || n->op != Op::Const || (u64)n->imm * S > (U.bytes ? U.bytes : 16u));
  }

  // the slot or global an address points into, else its base
  RIVR_NOINLINE static Inst* root(Inst* a, bool& object) {
    for (u32 d = 0; d < 16 && a->op == Op::Add; d++) {
      if (a->args[1]->op == Op::Slot || a->args[1]->op == Op::Global) {
        a = a->args[1];
        break;
      }
      a = a->args[0];
    }
    object = a->op == Op::Slot || a->op == Op::Global;
    return a;
  }
  // A store narrower than a vector into an array the loop reads, among the
  // instructions just before the loop (on its dominator path): its data is
  // likely still in the store buffer, and a vector load spanning several
  // such stores cannot take it from there (no store to load forwarding) but
  // waits for them, while each scalar load lies within one store.
  RIVR_NOINLINE bool recentlyStored() {
    const u32 WINDOW = 256;
    Vec<Block*> rpo;
    Vec<i32> order, idom;
    dominatorTree(f, rpo, order, idom);
    u32 seen = 0;
    for (Block* b = f->blocks[(u32)idom[H->id]];; b = f->blocks[(u32)idom[b->id]]) {
      for (u32 j = b->insts.n; j-- > 0 && seen < WINDOW;) {
        Inst* s = b->insts[j];
        if (s->dead || s->op == Op::DbgValue)
          continue;
        seen++;
        if ((s->op != Op::Store && s->op != Op::VStore) || (s->op == Op::Store && s->size >= (U.bytes ? U.bytes : 16u)))
          continue;
        bool so, mo;
        Inst* rs = root(s->args[0], so);
        for (const Mem& m : mem) {
          Inst* rm = root(m.base, mo);
          if (rs == rm || (so && mo && rs->op == rm->op && rs->imm == rm->imm))
            return true;
        }
      }
      if (seen >= WINDOW || !b->id || idom[b->id] < 0)
        return false;
    }
  }

  // --- transformation ---

  // ski rental (Karlin, Manasse, Rudolph and Sleator, "Competitive snoopy
  // caching", 1988): scalar steps until they cost what a vector attempt
  // does (made's blocks but skip0..skip1), its words from lanes at the unit's xfer
  RIVR_NOINLINE u32 rent(u32 skip0, u32 skip1) {
    u32 a = 0, s = 0;
    auto count = [&](Block* b) {
      u32 c = 0;
      for (Inst* x : b->insts) {
        bool w = x->op == Op::VAll || x->op == Op::VFirst || x->op == Op::VLoaded;
        c += x->dead || constLike(x) || x->op == Op::Phi || x->op == Op::DbgValue ? 0 : w ? 1 + U.xfer
                                                                                          : 1;
      }
      return c;
    };
    for (u32 j = 0; j < made.n; j++)
      if (j < skip0 || j >= skip1)
        a += count(made[j]);
    for (Block* b : chain)
      s += count(b);
    return s ? (a + s - 1) / s : 1;
  }
  Vec<Block*> made;  // the vector loops' blocks
  Block *dxSrc = nullptr, *dxTgt = nullptr;
  Vec<Pair<Block*, Inst*>> dxHits;
  RIVR_NOINLINE void emitStop(Block* blk, Inst* at, bool canDirect) {
    if (canDirect && dxTgt) {
      u32 q = 0;
      while (dxTgt->preds[q] != dxSrc)
        q++;
      br(blk, dxTgt);
      for (Inst* px : dxTgt->insts)
        if (px->op == Op::Phi)
          addArg(px, px->args[q] == iv ? at : px->args[q]);
      dxHits.push(makePair(blk, at));
      return;
    }
    br(blk, H);
    addArg(iv, at);
  }
  Block* blockAfter(Block* after) {
    Block* b = irBlockAfter(f, after);
    made.push(b);
    return b;
  }
  // an invariant in P: constants, slots and globals of the loop are copied
  RIVR_NOINLINE Inst* inv(Inst* x) {
    if (!inLoop(x))
      return x;
    if (inP[x->id])
      return inP[x->id];
    Inst* y = make(P, x->op, x->ty);
    y->imm = x->imm;
    return inP[x->id] = y;
  }
  RIVR_NOINLINE Inst* vec(Inst* x) override {
    if (laneValue(x))
      return vmap[x->id];
    if (!splats[x->id])
      splats[x->id] = mkV(P, Op::VSplat, inv(x));
    return splats[x->id];
  }
  RIVR_NOINLINE Inst* elem(Block* b, const Mem& m, Inst* idx) {
    Inst* _h0 = scaled(b, idx, S);
    Inst* a = mkW(b, Op::Add, inv(m.base), _h0);
    return m.disp ? mkW(b, Op::Add, a, k(b, m.disp)) : a;
  }

  bool strict() const { return U.align && !U.alignOpt; }
  // fixed units: an array the scalar loop surely loads at the next index
  // (before any lane condition) is read by aligned vectors, which stay in
  // one page, without page checks; a page-checked vector ahead of them
  // continues at an aligned index
  RIVR_NOINLINE i32 alignedMem() const {
    i32 al = -1;
    if (!ff)
      for (Block* b : chain) {
        for (u32 j = 0; j < mem.n && al < 0; j++)
          if (mem[j].op->bb == b)
            al = (i32)j;
        Inst* t = b->term();
        if (al >= 0 || (t->op == Op::CondBr && role[t->args[0]->id] != 4))
          break;
      }
    return al;
  }
  Inst* misalign(Block* b, i32 al, Inst* i, u32 bytes) {
    Inst* _h0 = k(b, bytes - 1);
    return mkW(b, Op::And, elem(b, mem[(u32)al], i), _h0);
  }
  RIVR_NOINLINE Block* checkGuard(Block* cur, Inst* ok, Inst* vi) {
    Block* next = blockAfter(cur);
    condbr(cur, ok, next, H);
    addArg(iv, vi);
    return next;
  }
  // amortize vector-to-core transfers and loop checks across 4 vectors
  u32 unrollOf(i32 al, bool aligned) const {
    return (U.xfer || U.earlyUnroll) && !ff && !M.size && M.level >= 2 && (al < 0 || aligned) ? 4 : 1;
  }
  // the loop from block B at index vi, continuing to phi x of block back
  RIVR_NOINLINE void emitLoop(Block* B, Inst* vi, bool aligned, Block* back, Inst* x, i32 al, u32 lanes,
                              const Vec<Inst*>* lims = nullptr) {
    // a single vector ahead of the aligned loop: the unit's entry width
    nl = !aligned && al >= 0 && !ff && U.entry && U.entry < U.bytes && U.entry >= S ? U.entry / S : 0;
    if (nl)
      lanes = nl;
    u32 unroll = unrollOf(al, aligned);
    u32 step = unroll * lanes;
    // a branch per check: bounds i < n of all lanes, then every array's
    // vector within the page of the previous element, else the scalar step
    Block* cur = B;
    auto check = [&](Inst* ok) { cur = checkGuard(cur, ok, vi); };
    u32 bi = 0;
    for (Block* b : chain) {
      Inst* t = b->term();
      if (t->op != Op::CondBr || role[t->args[0]->id] != 4)
        continue;
      Inst* c = t->args[0];
      if (!in[t->tgt[0]->id])
        fatal("internal: early exit bound on false");
      if (lims) {
        Inst* le = mkW(cur, c->op == Op::LtS ? Op::LeS : Op::LeU, vi, (*lims)[bi++]);
        le->imm = c->imm;
        check(le);
        continue;
      }
      Inst* nv = inv(c->args[1]);
      Inst* lt = mkW(cur, c->op, vi, nv);
      lt->imm = c->imm;
      check(lt);
      if (step > 1) {
        Inst* rem = mkW(cur, Op::Sub, nv, vi);
        Inst* ge = mkW(cur, Op::LeU, k(cur, step), rem);
        ge->imm = c->imm;
        check(ge);
      }
    }
    auto beforeLaneCond = [&](Block* mb) {
      for (Block* b : chain) {
        if (b == mb)
          return true;
        Inst* t = b->term();
        if (t->op == Op::CondBr && role[t->args[0]->id] != 4)
          return false;
      }
      return false;
    };
    for (u32 j = 0; j < mem.n; j++) {
      // with ff, loads before any lane condition execute at lane 0 (bounds
      // are already checked) and later lanes are first-faulting
      if (ff && beforeLaneCond(mem[j].op->bb))
        continue;
      const Mem& a = mem[aligned ? (u32)al : j];
      bool seen = aligned && a.base == mem[j].base && mem[j].disp == a.disp;
      for (u32 e = 0; e < j; e++)
        seen |= mem[e].base == mem[j].base && mem[e].disp == mem[j].disp;
      if (seen)
        continue;
      Inst* prev = mkW(cur, Op::Sub, vi, k(cur, 1));
      Inst* _h0 = k(cur, PAGE - 1);
      Inst* low = mkW(cur, Op::And, elem(cur, mem[j], prev), _h0);
      check(mkW(cur, Op::LeU, low, k(cur, (i64)PAGE - (i64)(step + 1) * S)));
    }
    // the body continues in the last check's block
    Block* VB = cur;
    Inst* got = nullptr;
    Inst* all = body(VB, vi, got);
    Inst* o01 = nullptr;
    if (unroll == 4) {
      Inst* a1 = body(VB, mkW(VB, Op::Add, vi, k(VB, lanes)), got);
      Inst* a2 = body(VB, mkW(VB, Op::Add, vi, k(VB, 2 * lanes)), got);
      Inst* a3 = body(VB, mkW(VB, Op::Add, vi, k(VB, 3 * lanes)), got);
      u64 half = 1ull << (8 * S - 1);
      auto nonNeg = [&](Inst* m) -> Inst* {
        if (m->op == Op::LtS && m->args[0]->op == Op::VSplat && m->args[0]->args[0]->op == Op::Const &&
            m->args[0]->args[0]->imm == -1)
          return m->args[1];
        if (m->op == Op::LtU && m->args[1]->op == Op::VSplat && m->args[1]->args[0]->op == Op::Const &&
            (u64)m->args[1]->args[0]->imm == half)
          return m->args[0];
        return nullptr;
      };
      Inst *v0 = nonNeg(all), *v1 = nonNeg(a1), *v2 = nonNeg(a2), *v3 = nonNeg(a3);
      if (v0 && v1 && v2 && v3 && !all->users.n && !a1->users.n && !a2->users.n && !a3->users.n) {
        Inst* neg1 = all->op == Op::LtS ? all->args[0] : mkV(P, Op::VSplat, k(P, -1));
        o01 = mkV(VB, Op::Or, v0, v1);
        Inst* o23 = mkV(VB, Op::Or, v2, v3);
        all = mkV(VB, Op::LtS, neg1, make(VB, Op::Or, lane, o01, o23));
      } else {
        Inst* _h1 = make(VB, Op::And, all->ty, a2, a3);
        all = make(VB, Op::And, all->ty, make(VB, Op::And, all->ty, all, a1), _h1);
      }
    }
    Inst* go = mkW(VB, Op::VAll, all);
    go->imm = nl;
    // down to the aligned index (at least one element on) only when continuing;
    // in an aligned loop, a continuation block lets vn coalesce into vi
    Block* VC = al >= 0 ? blockAfter(VB) : nullptr;
    Block* VNext = VC ? VC : VB;
    Inst* vn = mkW(VNext, Op::Add, vi, got ? got : k(VNext, step));
    if (VC) {
      if (!aligned) {
        Inst* m = misalign(VC, al, vn, lanes * S);
        vn = mkW(VC, Op::Sub, vn, S == 1 ? m : make(VC, Op::ShrL, IT_W, m, k(VC, log2u(S))));
      }
      br(VC, back);
    }
    addArg(x, vn);
    // a lane that stops: the scalar step at its index leaves the loop, as
    // every lane before it continues on all conditions (no stores)
    Block* VX = blockAfter(VC ? VC : VB);
    condbr(VB, go, VC ? VC : back, VX);
    if (unroll > 1) {
      Block* curX = VX;
      for (u32 u = 0; u < unroll; u++) {
        Inst* base = u ? mkW(curX, Op::Add, vi, k(curX, u * lanes)) : vi;
        // Earlier vectors have no sign bits set, so the prefix OR identifies
        // the stopping lane of the second and fourth vectors directly.
        Inst* m;
        if (o01 && u == 1)
          m = mkV(curX, Op::LtS, all->args[0], o01);
        else if (o01 && u == 3)
          m = all;
        else
          m = body(curX, base, got);
        Block* hit = u + 1 < unroll ? blockAfter(curX) : curX;
        Block* nxt = u + 1 < unroll ? blockAfter(hit) : nullptr;
        if (nxt)
          condbr(curX, mkW(curX, Op::VAll, m), nxt, hit);
        Inst* at = mkW(hit, Op::Add, base, make(hit, Op::VFirst, IT_W, m));
        emitStop(hit, at, !got);
        curX = nxt;
      }
    } else {
      Inst* first = make(VX, Op::VFirst, IT_W, !ff && U.partial && !nl ? body(VX, vi, got) : all);
      first->imm = nl;
      Inst* at = mkW(VX, Op::Add, vi, first);
      emitStop(VX, at, !got);
    }
    nl = 0;
  }

  RIVR_NOINLINE void transform() {
    loc = H->term()->loc;
    if (L->term()->op == Op::CondBr) {
      Vec<u32> lk;
      for (u32 k = 0; k < H->preds.n; k++)
        if (H->preds[k] == L)
          lk.push(k);
      L = splitEdges(M, f, H, lk, L, loc);
      chain.push(L);
      // the dominators' next computation numbers the blocks anew: now,
      // and the loop's blocks by the new numbers
      ensureDominators(f);
      irLoopBody(f, H, L, in);
    }
    // first-faulting units check one lane, the vector holds the lanes all loads read
    u32 lanes = ff ? 1 : U.bytes / S;
    // a preheader for the splats as the Vectorizer's
    Vec<u32> ks;
    for (u32 k = 0; k < H->preds.n; k++)
      if (H->preds[k] != L)
        ks.push(k);
    P = H->preds[ks[0]];
    if (ks.n > 1 || (P->succs.n != 1 && otherLoop(f, P, H)))
      P = splitEdges(M, f, H, ks, nullptr, loc);
    preB = P;
    vmap.resize(f->nextId);
    splats.resize(f->nextId);
    inP.resize(f->nextId);
    i32 al = alignedMem();
    dxSrc = dxTgt = nullptr;
    dxHits.clear();
    if (!ff) {
      Block *src = nullptr, *tgt = nullptr;
      u32 nCond = 0;
      for (Block* b : chain) {
        Inst* t = b->term();
        if (t->op == Op::CondBr && role[t->args[0]->id] != 4) {
          nCond++;
          src = b;
          tgt = t->tgt[in[t->tgt[0]->id] ? 1 : 0];
        }
      }
      bool onlyIv = nCond == 1 && tgt && !in[tgt->id];
      for (Block* b : chain)
        for (Inst* x : b->insts)
          if (onlyIv && !x->dead && x != iv && x->op != Op::DbgValue)
            for (Inst* u : x->users)
              if (!u->dead && u->op != Op::DbgValue && !inLoop(u))
                onlyIv = false;
      if (onlyIv) {
        dxSrc = src;
        dxTgt = tgt;
      }
    }
    Block* E = blockAfter(L);
    made.clear();
    // the latch goes to the vector loop: after a vector's exit or a failed
    // check one scalar step, from the preheader the probe's (probe())
    removeEdge(f, L, H);
    L->term()->tgt[0] = E;
    edge(L, E);
    Inst* ei = mkW(E, Op::Phi);
    addArg(ei, inc);
    if (al < 0) {
      emitLoop(E, ei, false, E, ei, al, lanes);
      probe(E, ei, ff || U.xfer ? rent(0, 0) : 0);
      return;
    }
    Block *VAP = blockAfter(E), *VU = strict() ? H : blockAfter(VAP);
    u32 alignBytes = unrollOf(al, true) * U.bytes;
    Inst* _h0 = k(E, 0);
    condbr(E, mkW(E, Op::Eq, misalign(E, al, ei, alignBytes), _h0), VAP, VU);
    if (strict())
      addArg(iv, ei);
    // check i < n and n - i >= step once before the aligned loop so its header
    // only compares vi against the hoisted limit lim = n - step
    Block* cur = VAP;
    u32 stepA = unrollOf(al, true) * lanes;
    Vec<Inst*> lims;
    for (Block* b : chain) {
      Inst* t = b->term();
      if (t->op != Op::CondBr || role[t->args[0]->id] != 4)
        continue;
      Inst* c = t->args[0];
      Inst* nv = inv(c->args[1]);
      Inst* lt = mkW(cur, c->op, ei, nv);
      lt->imm = c->imm;
      cur = checkGuard(cur, lt, ei);
      Inst* rem = mkW(cur, Op::Sub, nv, ei);
      Inst* ge = mkW(cur, Op::LeU, k(cur, stepA), rem);
      ge->imm = c->imm;
      cur = checkGuard(cur, ge, ei);
      lims.push(mkW(cur, Op::Sub, nv, k(cur, stepA)));
    }
    // the phi ahead of the limits computed in the last guard's block
    Block* VA = cur;
    Inst* vi = f->emitAt(VA, 0, Op::Phi, IT_W, loc);
    addArg(vi, ei);
    // an attempt runs the unaligned loop's checks, not the aligned loop
    u32 a0 = made.n;
    emitLoop(VA, vi, true, VA, vi, al, lanes, &lims);
    u32 a1 = made.n;
    if (!strict())
      emitLoop(VU, ei, false, E, ei, al, lanes);
    // When the only load is unconditional after the bounds checks, lane zero
    // makes its page safe. Enter the guarded scan without a scalar first step.
    // Strict units: an attempt may take a vector's elements in scalar steps
    // to an aligned index, as many first (the rent)
    if (bound && mem.n == 1 && !U.xfer && !strict()) {
      addArg(ei, iv->args[0]);
      moveEdge(f, P, H, E);
      repairDirect();
    } else
      probe(E, ei, ff || U.xfer ? rent(a0, a1) : strict() ? U.align / S
                                                          : 0);
  }

  RIVR_NOINLINE void repairDirect() {
    if (!dxHits.n)
      return;
    Opt::Repair rep(o);
    rep.reset(iv->ty);
    Vec<u8> skip;
    skip.assign(f->blocks.n, 0);
    for (Block* b : chain)
      skip[b->id] = 1;
    for (Block* b : made)
      skip[b->id] = 1;
    rep.dead = iv;
    rep.define(iv->bb, iv);
    for (const auto& h : dxHits)
      rep.define(h.first, h.second);
    rep.rewrite(iv, &skip);
  }

  // The preheader enters copies of the scalar chain: the first PEEL steps as
  // they are, for runs that end at once, then a loop that runs up to kc
  // steps (the rent) before the vector loop E; they leave to the loop's exits,
  // the SSA repair joins the values used there. Without a cost for words
  // from lanes, attempts on fixed units are cheap: none
  static const u32 PEEL = 2;
  RIVR_NOINLINE void probe(Block* E, Inst* ei, u32 kc) {
    if (!kc) {
      repairDirect();
      return;
    }
    u32 pk = 0;
    while (H->preds[pk] != P)
      pk++;
    Inst* j = iv->args[pk];
    // the chain's first test i < n: one bound for both, min(n, lim)
    Inst* t0 = H->term()->op == Op::CondBr ? H->term()->args[0] : nullptr;
    bool one = t0 && role[t0->id] == 4 && t0->args[0] == iv && !t0->imm && irSoleUser(t0) == H->term() && in[H->term()->tgt[0]->id];
    Inst *n = one ? inv(t0->args[1]) : nullptr, *lim = nullptr;
    u32 peel = kc > 2 * PEEL ? PEEL : 0;
    bool all = false;
    Block* head = nullptr;
    IdVec<Inst*> map;
    Vec<Inst*> outs, defs;  // outs: the loop's values used after it, defs their copies by step
    Vec<Block*> copy, at;
    for (Block* b : chain)
      for (Inst* x : b->insts) {
        bool out = false;
        for (Inst* u : x->users)
          out |= !inLoop(u);
        if (out)
          outs.push(x);
      }
    for (u32 p = 0; p <= peel; p++) {
      bool loop = p == peel;
      copy.clear();
      for (u32 c = 0; c < chain.n; c++)
        copy.push(f->newBlock(chain[c]));
      Block* S = loop && p ? f->newBlock(P) : copy[0];
      if (!p)
        moveEdge(f, P, H, S);
      else
        br(head, S);
      if (loop) {
        Block* sb = p ? S : P;
        lim = mkW(sb, Op::Add, j, k(sb, kc - p));
        // without a minimum: fewer elements than steps are one vector attempt
        all = one && p && !(M.features & FT_MINMAX);
        if (all) {
          condbr(S, mkW(S, t0->op, lim, n), copy[0], E);
          addArg(ei, j);
        } else {
          if (one)
            lim = mkW(sb, t0->op == Op::LtS ? Op::SMin : Op::UMin, lim, n);
          if (p)
            br(S, copy[0]);
        }
        j = mkW(copy[0], Op::Phi, j);
      }
      map.clear();
      map.resize(f->nextId);
      map[iv->id] = j;
      auto mapped = [&](Inst* a) { return a->id < map.n && map[a->id] ? map[a->id] : a; };
      // the new edge to the exit T beside chain block b's
      auto leave = [&](Block* b, Block* T) {
        u32 q = 0;
        while (T->preds[q] != b)
          q++;
        for (Inst* x : T->insts)
          if (x->op == Op::Phi)
            addArg(x, mapped(x->args[q]));
      };
      for (u32 c = 0; c < chain.n; c++) {
        Block *b = chain[c], *d = copy[c];
        for (Inst* x : b->insts) {
          if (x->dead || x->op == Op::Phi || x->op == Op::DbgValue || x == b->term() || (loop && one && x == t0))
            continue;
          Inst* y = make(d, x->op, x->ty);
          y->imm = x->imm;
          irCopyMeta(y, x);
          y->guess = true;
          y->loc = x->loc;
          for (Inst* a : x->args)
            addArg(y, mapped(a));
          map.resize(f->nextId);
          map[x->id] = y;
        }
        if (b == L) {
          Inst* jn = mapped(inc);
          if (!loop) {
            head = d;
          } else if (one) {
            br(d, copy[0]);
            addArg(j, jn);
          } else {
            condbr(d, mkW(d, Op::LtS, jn, lim), copy[0], E);
            addArg(j, jn);
            addArg(ei, jn);
          }
          break;
        }
        if (loop && all && b == H) {
          condbr(d, mkW(d, t0->op, j, lim), copy[1], E);
          addArg(ei, j);
          continue;
        }
        if (loop && one && b == H) {
          Block* Z = f->newBlock(b);  // the steps or the elements are used up
          condbr(d, mkW(d, t0->op, j, lim), copy[1], Z);
          condbr(Z, mkW(Z, t0->op, j, n), E, b->term()->tgt[1]);
          leave(b, b->term()->tgt[1]);
          addArg(ei, j);
          continue;
        }
        Inst* t = b->term();
        bool on = in[t->tgt[0]->id];
        Block* T = t->tgt[on];
        condbr(d, mapped(t->args[0]), on ? copy[c + 1] : T, on ? T : copy[c + 1]);
        leave(b, T);
      }
      for (Inst* x : outs) {
        u32 c = 0;
        while (chain[c] != x->bb)
          c++;
        at.push(copy[c]);
        defs.push(mapped(x));
      }
      if (!loop)
        j = mapped(inc);
    }
    Opt::Repair rep(o);
    Vec<u8> skip;
    for (u32 q = 0; q < outs.n; q++) {
      rep.reset(outs[q]->ty);
      if (!skip.n) {
        skip.assign(f->blocks.n, 0);
        for (Block* b : chain)
          skip[b->id] = 1;
        for (Block* b : made)
          skip[b->id] = 1;
      }
      rep.dead = outs[q];
      rep.define(outs[q]->bb, outs[q]);
      for (u32 p = q; p < defs.n; p += outs.n)
        rep.define(at[p], defs[p]);
      if (outs[q] == iv)
        for (const auto& h : dxHits)
          rep.define(h.first, h.second);
      rep.rewrite(outs[q], &skip);
    }
    if (dxHits.n) {
      bool hadIv = false;
      for (Inst* x : outs)
        hadIv |= x == iv;
      if (!hadIv)
        repairDirect();
    }
  }

  // the vector body in block b for elements idx..: loads, lane operations,
  // and the and of the conditions' continue masks. First-faulting units load first
  // (first-faulting, the lanes below the bound), then work on the lanes all
  // loads read: their number is got
  RIVR_NOINLINE Inst* body(Block* VB, Inst* vi, Inst*& got) {
    bool part = ff;
    Inst* vl;
    if (part) {
      Inst* rem = bound ? mkW(VB, Op::Sub, inv(bound->args[1]), vi) : k(VB, (i64)1 << 30);
      vl = mkW(VB, Op::VLen, rem);
      vl->imm = S;
    } else {
      vl = k(VB, nl ? nl : U.bytes / S);
    }
    Inst* all = nullptr;
    for (u32 pass = part ? 0 : 1; pass < 2; pass++) {
      if (part && pass == 1) {
        Inst* n = mkW(VB, Op::VLoaded, vl);
        n->imm = S;
        got = mkW(VB, Op::VLen, n);
        got->imm = S;
      }
      for (Block* b : chain)
        for (Inst* x : b->insts) {
          // the transformation's own instructions (the scalar steps' counter)
          // have no role: the analysis never saw them
          if (x->dead || x->id >= role.n)
            continue;
          if (x->op == Op::Load) {
            if (part && pass)
              continue;
            bool seen = false;
            for (const Mem& m : mem)
              if (m.op == x) {
                Inst* v = mkV(VB, Op::VLoad, elem(VB, m, vi), vl);
                v->size = (u8)S;
                v->aux = strict() ? 2 : part;
                v->tc = x->tc;
                vmap[x->id] = v;
                seen = true;
              }
            if (!seen)
              fatal("internal: early exit load missing");
          } else if (!pass) {
            continue;
          } else if (role[x->id] == 1) {
            if (x->op == Op::SExt || x->op == Op::ZExt) {
              vmap[x->id] = vec(x->args[0]);
              continue;
            }
            if (isCmp(x->op)) {
              vmap[x->id] = emitIntCmpMask(VB, P, x, false);
              continue;
            }
            // a != b (true unordered) as not a == b (ordered)
            if (isFCmp(x->op)) {
              Inst* _h0 = vec(x->args[1]);
              Inst* m = mkV(VB, x->op == Op::FNe ? Op::FEq : x->op, vec(x->args[0]), _h0);
              vmap[x->id] = x->op == Op::FNe ? notMask(VB, m) : m;
              continue;
            }
            Inst* _h1 = x->args.n > 1 ? vec(x->args[1]) : nullptr;
            vmap[x->id] = mkV(VB, x->op, vec(x->args[0]), _h1);
          } else if (x->op == Op::CondBr) {
            Inst* c = x->args[0];
            bool onTrue = in[x->tgt[0]->id];
            if (role[c->id] == 4)
              continue;
            Inst* vm = vmap[c->id];
            Inst* m = onTrue ? vm : notMask(VB, vm);
            all = all ? mkV(VB, Op::And, all, m) : m;
          }
        }
    }
    return all;
  }
};

}  // namespace

static bool isU8AbsDiff(Inst* v) {
  auto isU8Vec = [](Inst* x, bool& sg) -> bool {
    if (x->op == Op::ZExt && x->args.n == 1 && x->args[0]->ty == IT_V8) {
      sg = false;
      return true;
    }
    if (x->op == Op::VLoad && x->size == 1) {
      sg = x->sign;
      return true;
    }
    return false;
  };
  auto isU8Sub = [&](Inst* d) -> bool {
    bool s0 = false, s1 = false;
    return d->op == Op::Sub && d->args.n == 2 && isU8Vec(d->args[0], s0) && isU8Vec(d->args[1], s1) && s0 == s1;
  };
  if (v->op == Op::Abs && v->args.n == 1)
    return isU8Sub(v->args[0]);
  if (v->op == Op::SMax && v->args.n == 2) {
    Inst *a = v->args[0], *b = v->args[1];
    if (b->op == Op::Neg && b->args.n == 1 && b->args[0] == a && isU8Sub(a))
      return true;
    if (a->op == Op::Neg && a->args.n == 1 && a->args[0] == b && isU8Sub(b))
      return true;
    if (b->op == Op::Sub && b->args.n == 2 && b->args[0]->op == Op::VSplat &&
        b->args[0]->args[0]->op == Op::Const && b->args[0]->args[0]->imm == 0 && b->args[1] == a && isU8Sub(a))
      return true;
  }
  return false;
}

// Hoist horizontal integer VRed sums out of single-block counted outer loops
// (e.g. 16x16 block SAD): sum_y VRed(v_y) -> VRed(sum_y v_y) when lanes cannot overflow.
bool Opt::hoistOuterVRed() {
  bool any = false;
  for (Block* B : f->blocks) {
    if (B->preds.n != 2 || !B->insts.n)
      continue;
    Inst* term = B->term();
    if (term->op != Op::CondBr)
      continue;
    auto isBack = [&](Block* t) -> bool {
      if (t == B)
        return true;
      if (t->preds.n == 1 && t->preds[0] == B && t->term() && t->term()->op == Op::Br && t->term()->tgt[0] == B) {
        for (Inst* x : t->insts)
          if (!x->dead && x->op != Op::DbgValue && x != t->term())
            return false;
        return true;
      }
      return false;
    };
    Block* latch = term->tgt[0];
    if (!isBack(latch) || term->tgt[1] == B)
      continue;
    u32 bi = B->preds[0] == latch ? 0 : B->preds[1] == latch ? 1
                                                             : 2;
    if (bi == 2)
      continue;
    u32 pi = 1 - bi;
    Block* P = B->preds[pi];
    Block* E = term->tgt[1];
    if (P->succs.n != 1 || E->preds.n != 1)
      continue;
    // Match constant trip count K >= 2: iv = Phi(0, iv1), iv1 = Add(iv, 1), CondBr(LtS/LtU/Ne(iv1, K), B, E).
    Inst* cond = term->args[0];
    if ((cond->op != Op::LtS && cond->op != Op::LtU && cond->op != Op::Ne) || cond->imm || cond->args.n != 2 ||
        cond->args[1]->op != Op::Const || cond->args[1]->imm < 2)
      continue;
    u64 K = (u64)cond->args[1]->imm;
    Inst* iv1 = cond->args[0];
    if (iv1->op != Op::Add || iv1->bb != B || iv1->args.n != 2 || iv1->args[1]->op != Op::Const || iv1->args[1]->imm != 1)
      continue;
    Inst* iv = iv1->args[0];
    if (iv->op != Op::Phi || iv->bb != B || iv->args.n != 2 || iv->args[bi] != iv1 ||
        iv->args[pi]->op != Op::Const || iv->args[pi]->imm != 0)
      continue;

    u32 nVLen = 0;
    bool hasCall = false;
    for (Inst* x : B->insts) {
      if (x->dead)
        continue;
      if (x->op == Op::VLen)
        nVLen++;
      if (isCall(x->op) || x->op == Op::Syscall || x->op == Op::Asm)
        hasCall = true;
    }

    for (u32 idx = 0; idx < B->insts.n; idx++) {
      Inst* s = B->insts[idx];
      if (s->dead || s->op != Op::Phi)
        continue;
      if (s->ty != IT_W || s->args.n != 2)
        continue;
      Inst* init = s->args[pi];
      Inst* backVal = s->args[bi];
      Inst* s1 = backVal;
      u32 extBits = 0;
      if (!s1->dead && s1->op == Op::ZExt && s1->bb == B && s1->imm >= 32 && s1->args.n == 1) {
        extBits = (u32)s1->imm;
        s1 = s1->args[0];
      }
      if (s1->dead || s1->op != Op::Add || s1->bb != B || s1->args.n != 2)
        continue;
      // s must only be used by s1.
      u32 sUses = 0;
      for (Inst* u : s->users)
        if (!u->dead && u->op != Op::DbgValue)
          sUses++;
      if (sUses != 1)
        continue;
      Inst* h = s1->args[0] == s ? s1->args[1] : s1->args[1] == s ? s1->args[0]
                                                                  : nullptr;
      if (!h || h->dead || h->op != Op::VRed || h->bb != B || h->imm != (i64)Op::Add || h->aux > 1 || h->args.n < 2)
        continue;
      u32 hUses = 0;
      for (Inst* u : h->users)
        if (!u->dead && u->op != Op::DbgValue)
          hUses++;
      if (hUses != 1)
        continue;
      // backVal (and s1 if unwrapped) must not be used inside B except by s / backVal.
      bool usedInB = false;
      for (Inst* u : backVal->users)
        if (!u->dead && u->op != Op::DbgValue && u->bb == B && u != s) {
          usedInB = true;
          break;
        }
      if (s1 != backVal)
        for (Inst* u : s1->users)
          if (!u->dead && u->op != Op::DbgValue && u != backVal) {
            usedInB = true;
            break;
          }
      if (usedInB)
        continue;
      Inst* v = h->args[0];
      Inst* vl = h->args[1];
      u8 vt = v->ty;
      if (!isVecTy(vt) || isVecFloat(vt) || v->bb != B)
        continue;
      // Prove lane sums (and modular VRed aux 0 across all lanes) cannot overflow across K iterations.
      bool isZeroAccW = v->op == Op::VAccW && v->args.n >= 2 && v->args[0]->op == Op::VSplat &&
                        v->args[0]->args[0]->op == Op::Const && v->args[0]->args[0]->imm == 0 &&
                        v->args[1]->ty == IT_V8;
      u32 laneBits = laneBytes(vt) * 8u;
      u64 maxPerLane = isZeroAccW ? 255ull * laneBytes(vt) : isU8AbsDiff(v) ? 255ull
                                                                            : 0ull;
      u64 lim = lowMask(laneBits);
      bool safe = false;
      if (vt == IT_V64)
        safe = true;
      else if (maxPerLane)
        safe = K <= lim / maxPerLane;
      if (safe && h->aux == 0) {
        u32 effBits = extBits ? extBits : M->wordBits;
        if (effBits > laneBits) {
          u64 maxLanes = 0;
          if (vl->op == Op::Const && vl->imm > 0) {
            maxLanes = (u64)vl->imm;
            if (M->vec.bytes && maxLanes > M->vec.bytes / laneBytes(vt))
              maxLanes = M->vec.bytes / laneBytes(vt);
          } else if (M->vec.bytes) {
            maxLanes = M->vec.bytes / laneBytes(vt);
          } else if (vl->op == Op::VLen && vl->args.n == 1 && vl->args[0]->op == Op::Const && vl->args[0]->imm > 0) {
            maxLanes = (u64)vl->args[0]->imm;
          }
          safe = maxPerLane && maxLanes && K <= lim / maxPerLane && maxLanes <= lim / (K * maxPerLane);
        }
      }
      if (!safe)
        continue;
      bool hoistVl = false;
      if (vl->bb == B) {
        if (vl->op == Op::VLen && vl->args.n == 1 && vl->args[0]->op == Op::Const && nVLen == 1 && !hasCall)
          hoistVl = true;
        else if (vl->op != Op::Const)
          continue;
      } else if (!M->vec.bytes && (nVLen || hasCall)) {
        continue;
      }
      bool foldAccW = isZeroAccW && irRealUsers(v, 2) == 1;
      if (!foldAccW && !(M->vec.caps[vt - IT_V8] & VC_ADD))
        continue;

      // 1. Insert zero splat (and hoisted vl) at the end of preheader P.
      auto insPre = [&](Inst* x) {
        x->bb = P;
        P->insts.insert(P->insts.n - 1, x);
      };
      Inst* zc = f->newInst(Op::Const, IT_W, nullptr, s->loc);
      zc->imm = 0;
      insPre(zc);
      Inst* zvec = f->newInst(Op::VSplat, vt, nullptr, s->loc);
      addArg(zvec, zc);
      insPre(zvec);
      auto findInst = [](Block* blk, Inst* x) -> u32 {
        for (u32 k = 0; k < blk->insts.n; k++)
          if (blk->insts[k] == x)
            return k;
        return blk->insts.n;
      };
      if (hoistVl) {
        Inst* vlArg = vl->args[0];
        if (vlArg->bb == B) {
          Inst* nc = f->newInst(Op::Const, IT_W, nullptr, vlArg->loc);
          nc->imm = vlArg->imm;
          insPre(nc);
          removeUser(vl->args[0], vl);
          vl->args[0] = nc;
          nc->users.push(vl);
        }
        B->insts.erase(findInst(B, vl));
        insPre(vl);
        nVLen = 0;
      } else if (vl->bb == B && vl->op == Op::Const) {
        Inst* nc = f->newInst(Op::Const, IT_W, nullptr, vl->loc);
        nc->imm = vl->imm;
        insPre(nc);
        vl = nc;
      }

      // 2. Create vector accumulator Phi in B.
      Inst* vacc = f->newInst(Op::Phi, vt, B, s->loc);
      B->insts.insert(idx, vacc);
      idx++;
      Inst* vacc1 = nullptr;
      if (foldAccW) {
        removeUser(v->args[0], v);
        v->args[0] = vacc;
        vacc->users.push(v);
        vacc1 = v;
      } else {
        vacc1 = f->newInst(Op::Add, vt, B, h->loc);
        addArg(vacc1, vacc);
        addArg(vacc1, v);
        B->insts.insert(findInst(B, v) + 1, vacc1);
      }
      if (pi == 0) {
        addArg(vacc, zvec);
        addArg(vacc, vacc1);
      } else {
        addArg(vacc, vacc1);
        addArg(vacc, zvec);
      }

      // 3. Emit single VRed in exit block E after Phis.
      u32 epos = 0;
      while (epos < E->insts.n && E->insts[epos]->op == Op::Phi)
        epos++;
      Inst* hOut = f->newInst(Op::VRed, h->ty, E, h->loc);
      hOut->imm = h->imm;
      hOut->aux = h->aux;
      addArg(hOut, vacc1);
      addArg(hOut, vl);
      E->insts.insert(epos++, hOut);
      Inst* sOut = hOut;
      if (!(init->op == Op::Const && init->imm == 0)) {
        sOut = f->newInst(Op::Add, IT_W, E, s1->loc);
        addArg(sOut, init);
        addArg(sOut, hOut);
        E->insts.insert(epos++, sOut);
      }
      if (extBits) {
        Inst* z = f->newInst(Op::ZExt, IT_W, E, backVal->loc);
        z->imm = extBits;
        addArg(z, sOut);
        E->insts.insert(epos++, z);
        sOut = z;
      }
      // The exit value cannot describe an in-loop debug marker. Leave it for killInst.
      Vec<Inst*> uses;
      for (Inst* u : backVal->users)
        uses.push(u);
      for (Inst* u : uses) {
        if (u->bb == B || u->dead)
          continue;
        for (u32 k = 0; k < u->args.n; k++)
          if (u->args[k] == backVal) {
            u->args[k] = sOut;
            sOut->users.push(u);
          }
        removeUser(backVal, u);
      }
      if (backVal != s1)
        killInst(backVal);
      killInst(h);
      killInst(s1);
      killInst(s);
      any = true;
    }
  }
  return any;
}

// Factor common power-of-two shifts and shared signed pairs across vector
// integer linear-combination trees (exact in modular two's-complement lanes).
RIVR_NOINLINE void factorVecLinear(IRModule& M, IRFunc* f) {
  struct Term {
    Inst* v;
    i32 sign;
    u32 sh;
    u32 root;
  };
  auto isVecInt = [](u8 ty) { return ty >= IT_V8 && ty <= IT_V64; };
  Vec<Inst*> roots, workV, pos, neg, gpos, gneg, created;
  Vec<i32> workS;
  Vec<u32> workSh, shifts;
  Vec<u8> changed;
  Vec<Term> terms;
  for (Block* b : f->blocks) {
    roots.clear();
    changed.clear();
    terms.clear();
    // the place behind x, behind all phis if it is one or of another block
    auto instPos = [&](Inst* x) -> u32 {
      if (x->bb != b || x->op == Op::Phi) {
        u32 p = 0;
        while (p < b->insts.n && b->insts[p]->op == Op::Phi)
          p++;
        return p;
      }
      for (u32 k = 0; k < b->insts.n; k++)
        if (b->insts[k] == x)
          return k + 1;
      return b->insts.n;
    };
    auto isVlBarrier = [](Inst* x) {
      return !x->dead && (x->op == Op::VLen || isCall(x->op) || x->op == Op::Syscall || x->op == Op::Asm);
    };
    auto vlBarrierBetween = [&](u32 lo, u32 hi) {
      for (u32 k = lo; k < hi; k++)
        if (isVlBarrier(b->insts[k]))
          return true;
      return false;
    };
    for (Inst* r : b->insts) {
      if (r->dead || (r->op != Op::Add && r->op != Op::Sub) || !isVecInt(r->ty) ||
          !(M.vec.caps[r->ty - IT_V8] & VC_ADD))
        continue;
      u32 bits = 8u << (r->ty - IT_V8);
      Inst* su = irSoleUser(r);
      if (su && su->bb == b && su->ty == r->ty &&
          (su->op == Op::Add || su->op == Op::Sub || su->op == Op::Neg ||
           (su->op == Op::Shl && su->args[0] == r && su->args[1]->op == Op::Const)) &&
          (M.vec.bytes || !vlBarrierBetween(instPos(r), instPos(su) - 1)))
        continue;
      u32 rPos = M.vec.bytes ? 0 : instPos(r) - 1;
      u32 start = terms.n;
      u32 ri = roots.n;
      workV.clear();
      workS.clear();
      workSh.clear();
      workV.push(r);
      workS.push(1);
      workSh.push(0);
      bool overflow = false;
      while (workV.n) {
        Inst* x = workV.back();
        i32 sg = workS.back();
        u32 sh = workSh.back();
        workV.pop();
        workS.pop();
        workSh.pop();
        if (x->bb == b && x->ty == r->ty && (x == r || irSoleUser(x) != nullptr) &&
            (M.vec.bytes || x == r || !vlBarrierBetween(instPos(x), rPos))) {
          if (x->op == Op::Add || x->op == Op::Sub) {
            workV.push(x->args[1]);
            workS.push(x->op == Op::Sub ? -sg : sg);
            workSh.push(sh);
            workV.push(x->args[0]);
            workS.push(sg);
            workSh.push(sh);
            continue;
          }
          if (x->op == Op::Neg) {
            workV.push(x->args[0]);
            workS.push(-sg);
            workSh.push(sh);
            continue;
          }
          if (x->op == Op::Shl && x->args[1]->op == Op::Const && x->args[1]->imm > 0 &&
              (u64)x->args[1]->imm < bits && sh + (u32)x->args[1]->imm < bits) {
            workV.push(x->args[0]);
            workS.push(sg);
            workSh.push(sh + (u32)x->args[1]->imm);
            continue;
          }
        }
        if (terms.n - start >= 64) {
          overflow = true;
          break;
        }
        terms.push(Term{x, sg, sh, ri});
      }
      if (overflow) {
        terms.n = start;
        continue;
      }
      // Cancel opposite identical (v, sh) pairs.
      bool mod = false;
      for (u32 i = start; i < terms.n; i++) {
        if (!terms[i].sign)
          continue;
        for (u32 j = i + 1; j < terms.n; j++)
          if (terms[j].sign == -terms[i].sign && terms[j].v == terms[i].v && terms[j].sh == terms[i].sh) {
            terms[i].sign = terms[j].sign = 0;
            mod = true;
            break;
          }
      }
      u32 dst = start;
      for (u32 i = start; i < terms.n; i++)
        if (terms[i].sign)
          terms[dst++] = terms[i];
      terms.n = dst;
      if (terms.n - start < 3 && !mod) {
        terms.n = start;
        continue;
      }
      // Phase 1: check if any shift > 0 has >= 2 terms to factor.
      for (u32 i = start; i < terms.n && !mod; i++)
        if (terms[i].sh > 0)
          for (u32 j = i + 1; j < terms.n; j++)
            if (terms[j].sh == terms[i].sh) {
              mod = true;
              break;
            }
      roots.push(r);
      changed.push(mod ? 1 : 0);
    }
    if (!roots.n)
      continue;
    Vec<u32> rootStart;
    rootStart.assign(roots.n + 1, terms.n);
    for (u32 k = terms.n; k-- > 0;)
      rootStart[terms[k].root] = k;
    for (u32 ri = roots.n; ri-- > 0;)
      if (rootStart[ri] > rootStart[ri + 1])
        rootStart[ri] = rootStart[ri + 1];
    // Phase 2: extract shared signed pairs among unshifted terms across roots.
    for (u32 iter = 0; iter < 64 && roots.n >= 2; iter++) {
      Inst *bestU = nullptr, *bestV = nullptr;
      bool bestSame = false;
      u8 bestTy = IT_VOID;
      u32 bestCnt = 1, bestRi = 0;
      for (u32 i = 0; i < terms.n; i++) {
        if (terms[i].sh != 0 || !terms[i].sign)
          continue;
        u32 ri = terms[i].root;
        u8 ty = roots[ri]->ty;
        u32 pRi = M.vec.bytes ? 0 : instPos(roots[ri]) - 1;
        for (u32 j = i + 1; j < rootStart[ri + 1]; j++) {
          if (terms[j].sh != 0 || !terms[j].sign || terms[i].v == terms[j].v)
            continue;
          Inst *u = terms[i].v, *v = terms[j].v;
          if (u->id > v->id)
            std::swap(u, v);
          bool same = terms[i].sign == terms[j].sign;
          u32 cnt = 1;
          for (u32 rj = ri + 1; rj < roots.n; rj++) {
            if (roots[rj]->ty != ty)
              continue;
            if (!M.vec.bytes && vlBarrierBetween(pRi, instPos(roots[rj]) - 1))
              break;
            i32 su = 0, sv = 0;
            for (u32 k = rootStart[rj]; k < rootStart[rj + 1]; k++) {
              if (terms[k].sh != 0 || !terms[k].sign)
                continue;
              if (terms[k].v == u && !su)
                su = terms[k].sign;
              else if (terms[k].v == v && !sv)
                sv = terms[k].sign;
            }
            if (su && sv && (su == sv) == same)
              cnt++;
          }
          if (cnt > bestCnt) {
            bestCnt = cnt;
            bestU = u;
            bestV = v;
            bestSame = same;
            bestTy = ty;
            bestRi = ri;
          }
        }
      }
      if (bestCnt < 2)
        break;
      u32 pu = instPos(bestU), pv = instPos(bestV);
      u32 insAt = pu > pv ? pu : pv;
      u32 pBest = M.vec.bytes ? 0 : instPos(roots[bestRi]) - 1;
      if (!M.vec.bytes) {
        for (u32 k = pBest; k-- > insAt;)
          if (isVlBarrier(b->insts[k])) {
            insAt = k + 1;
            break;
          }
      }
      Inst* pair = f->newInst(bestSame ? Op::Add : Op::Sub, bestTy, b, bestU->loc, bestU, bestV);
      b->insts.insert(insAt, pair);
      if (!M.vec.bytes)
        pBest = instPos(roots[bestRi]) - 1;
      for (u32 ri = 0; ri < roots.n; ri++) {
        if (roots[ri]->ty != bestTy)
          continue;
        if (!M.vec.bytes) {
          u32 pR = instPos(roots[ri]) - 1;
          if (vlBarrierBetween(pBest < pR ? pBest : pR, pBest < pR ? pR : pBest))
            continue;
        }
        u32 iu = ~0u, iv = ~0u;
        for (u32 k = rootStart[ri]; k < rootStart[ri + 1]; k++) {
          if (terms[k].sh != 0 || !terms[k].sign)
            continue;
          if (terms[k].v == bestU && iu == ~0u)
            iu = k;
          else if (terms[k].v == bestV && iv == ~0u)
            iv = k;
        }
        if (iu != ~0u && iv != ~0u && (terms[iu].sign == terms[iv].sign) == bestSame) {
          terms[iu].v = pair;
          terms[iv].sign = 0;
          changed[ri] = 1;
        }
      }
    }
    // Phase 3: rebuild each modified root in place before r.
    auto sumTree = [&](Vec<Inst*>& xs, u8 ty, Loc loc, Vec<Inst*>& out) -> Inst* {
      while (xs.n > 1) {
        u32 n = 0;
        for (u32 k = 0; k + 1 < xs.n; k += 2) {
          Inst* a = f->newInst(Op::Add, ty, b, loc, xs[k], xs[k + 1]);
          out.push(a);
          xs[n++] = a;
        }
        if (xs.n & 1)
          xs[n++] = xs.back();
        xs.n = n;
      }
      return xs[0];
    };
    for (u32 ri = 0; ri < roots.n; ri++) {
      if (!changed[ri])
        continue;
      Inst* r = roots[ri];
      u8 ty = r->ty;
      shifts.clear();
      for (u32 k = 0; k < terms.n; k++) {
        if (terms[k].root != ri || !terms[k].sign)
          continue;
        bool seen = false;
        for (u32 s : shifts)
          if (s == terms[k].sh) {
            seen = true;
            break;
          }
        if (!seen)
          shifts.push(terms[k].sh);
      }
      pos.clear();
      neg.clear();
      created.clear();
      for (u32 sh : shifts) {
        gpos.clear();
        gneg.clear();
        for (u32 k = 0; k < terms.n; k++)
          if (terms[k].root == ri && terms[k].sign && terms[k].sh == sh)
            (terms[k].sign > 0 ? gpos : gneg).push(terms[k].v);
        if (sh == 0) {
          for (Inst* v : gpos)
            pos.push(v);
          for (Inst* v : gneg)
            neg.push(v);
          continue;
        }
        Inst* shK = f->newInst(Op::Const, IT_W, b, r->loc);
        shK->imm = (i64)sh;
        if (gpos.n && gneg.n) {
          Inst* ps = sumTree(gpos, ty, r->loc, created);
          Inst* ns = sumTree(gneg, ty, r->loc, created);
          Inst* d = f->newInst(Op::Sub, ty, b, r->loc, ps, ns);
          Inst* s = f->newInst(Op::Shl, ty, b, r->loc, d, shK);
          created.push(d);
          created.push(shK);
          created.push(s);
          pos.push(s);
        } else {
          bool isPos = gpos.n > 0;
          Inst* gs = sumTree(isPos ? gpos : gneg, ty, r->loc, created);
          Inst* s = f->newInst(Op::Shl, ty, b, r->loc, gs, shK);
          created.push(shK);
          created.push(s);
          (isPos ? pos : neg).push(s);
        }
      }
      Inst* res;
      if (pos.n && neg.n) {
        Inst* ps = sumTree(pos, ty, r->loc, created);
        Inst* ns = sumTree(neg, ty, r->loc, created);
        res = f->newInst(Op::Sub, ty, b, r->loc, ps, ns);
        created.push(res);
      } else if (pos.n) {
        res = sumTree(pos, ty, r->loc, created);
      } else if (neg.n) {
        Inst* ns = sumTree(neg, ty, r->loc, created);
        res = f->newInst(Op::Neg, ty, b, r->loc, ns);
        created.push(res);
      } else {
        Inst* z = f->newInst(Op::Const, IT_W, b, r->loc);
        z->imm = 0;
        res = f->newInst(Op::VSplat, ty, b, r->loc, z);
        created.push(z);
        created.push(res);
      }
      u32 rpos = 0;
      while (rpos < b->insts.n && b->insts[rpos] != r)
        rpos++;
      for (Inst* c : created)
        b->insts.insert(rpos++, c);
      replaceAllUses(r, res);
      for (u32 k = rootStart[ri + 1]; k < terms.n; k++)
        if (terms[k].v == r)
          terms[k].v = res;
    }
  }
}

namespace {

// Outer loops with loops inside whose branches every step takes alike (Nuzman
// and Zaks, "Outer-loop vectorization: revisited for short SIMD
// architectures", PACT 2008): a vector holds a value of consecutive steps;
// values equal or linear in the counter stay words, those of the first of
// these steps. Neither masks nor reductions: the inner loops' sums keep their
// order. Ahead of vectors in the inner loops, which add up their lanes and
// take a scalar rest in every step, unless those have more lanes (of loads
// narrower than their sums) or many steps: tested where not known. Scalable
// units take the last steps in lanes too.
struct OuterLoop : Vectorizer {
  // MANY: the vectors an inner loop is better for
  static constexpr u32 MAXI = 160, COPIES = 4, MANY = 8;
  IdVec<i64> diff;             // by id: a word's difference between steps
  IdVec<Inst*> words, usplat;  // by id: the body's copy of a word and its splat
  IdVec<u8> needSplat;         // by id: an operand of lanes
  Vec<Block*> cb;              // by block id: the copy being emitted
  IdVec<Inst*> vecs[COPIES], cmps[COPIES];
  u32 copies = 1;
  bool wide;  // only loads as wide as the lanes
  // the starts and ends of inner loops that may be vector loops
  Vec<Pair<Inst*, Inst*>> counts;

  OuterLoop(IRModule& m, IRFunc* fn, LoopHeaders& loops, bool wide) : Vectorizer(m, fn, loops), wide(wide) {}

  // whether x is a word, by d more in each step
  bool word(Inst* x, i64& d) {
    d = !inLoop(x) || constLike(x) ? 0 : diff[x->id];
    return !inLoop(x) || constLike(x) || role[x->id] == WORD;
  }
  bool same(Inst* x) {
    i64 d;
    return word(x, d) && !d;
  }
  bool lanesOf(Inst* x) { return inLoop(x) && role[x->id] == 1; }

  // x's kind by those of its operands: lanes, or a word and its difference
  // (0: operands not yet known)
  RIVR_NOINLINE u8 kind(Inst* x, i64& d) {
    i64 a = 0, b = 0;
    d = 0;
    if (x->op == Op::Phi) {
      bool any = false;
      for (Inst* y : x->args) {
        if (inLoop(y) && !constLike(y) && !role[y->id])
          continue;
        if (!word(y, a) || (any && a != d))
          return 1;
        d = a;
        any = true;
      }
      return any ? (u8)WORD : 0;
    }
    for (Inst* y : x->args)
      if (inLoop(y) && !constLike(y) && !role[y->id])
        return 0;
    if (x->op == Op::Load)
      return same(x->args[0]) ? (u8)WORD : 1;
    bool all = true;
    for (Inst* y : x->args)
      all &= same(y);
    if (all)
      return WORD;
    if (x->ty != IT_W || !word(x->args[0], a) || (x->args.n > 1 && !word(x->args[1], b)))
      return 1;
    Inst* c = x->args.n > 1 ? x->args[1] : nullptr;
    bool of = true;
    if (x->op == Op::Add)
      of = __builtin_add_overflow(a, b, &d);
    else if (x->op == Op::Sub)
      of = __builtin_sub_overflow(a, b, &d);
    else if (x->op == Op::Mul && (isC(c) || isC(x->args[0])))
      of = isC(c) ? __builtin_mul_overflow(a, c->imm, &d) : __builtin_mul_overflow(b, x->args[0]->imm, &d);
    else if (x->op == Op::Shl && isC(c) && (u64)c->imm < 32)
      of = __builtin_mul_overflow(a, 1ll << c->imm, &d);
    else if (isExt(x) && fits(range(x->args[0]), (u32)x->imm, x->op == Op::SExt)) {
      d = a;
      of = false;
    }
    return of ? 1 : (u8)WORD;
  }

  // address a as a sum of terms by constant factors, and a constant
  struct Term {
    static constexpr bool relocatable = true;
    Inst* x;
    i64 by;
  };
  RIVR_NOINLINE void terms(Inst* a, u64 by, Vec<Term>& ts, u64& k0, u32 depth = 8) {
    if (isC(a)) {
      k0 += by * (u64)a->imm;
      return;
    }
    if (depth && (a->op == Op::Add || a->op == Op::Sub)) {
      terms(a->args[0], by, ts, k0, depth - 1);
      terms(a->args[1], a->op == Op::Sub ? 0 - by : by, ts, k0, depth - 1);
      return;
    }
    if (depth && isC(a->op == Op::Shl || a->op == Op::Mul ? a->args[1] : a) && (a->op == Op::Mul || (u64)a->args[1]->imm < 64)) {
      terms(a->args[0], a->op == Op::Mul ? by * (u64)a->args[1]->imm : by << a->args[1]->imm, ts, k0, depth - 1);
      return;
    }
    for (Term& t : ts)
      if (t.x == a) {
        t.by = (i64)((u64)t.by + by);
        return;
      }
    ts.push(Term{a, (i64)by});
  }
  // the accesses x and y of whole vectors of steps touch no element in common
  // but in the same step: distinct objects, or a difference of zero or of a
  // vector's bytes at least, in inner loops only a row apart that is no
  // narrower
  RIVR_NOINLINE bool apart(Inst* x, Inst* y, u32 span) {
    if (!mayAliasBase(M, x->args[0], y->args[0]))
      return true;
    i64 dx, dy;
    if (!word(x->args[0], dx) || !word(y->args[0], dy) || dx != dy || x->size != y->size)
      return false;
    Vec<Term> ts;
    u64 k0 = 0;
    terms(x->args[0], 1, ts, k0);
    u32 rows = 0;
    for (const Term& t : ts) {
      if (!t.by || t.x == iv || invariant(t.x))
        continue;
      i64 d;
      if (++rows > 1 || !word(t.x, d) || d || (t.by < 0 ? 0 - (u64)t.by : (u64)t.by) < span)
        return false;
    }
    terms(y->args[0], ~0ull, ts, k0);
    for (const Term& t : ts)
      if (t.by)
        return false;
    i64 d = (i64)k0;
    return !d || (!rows && (d >= (i64)span || d <= -(i64)span));
  }

  // whether the loop of latch l has at most MAXB blocks and a loop among them
  RIVR_NOINLINE bool smallNest(Block* h, Block* l) {
    Vec<Block*> bs;
    bs.push(h);
    bs.push(l);
    bool nest = false;
    for (u32 k = 1; k < bs.n; k++) {
      if (bs[k]->id >= f->domIn.n)  // made here: vectors
        return false;
      nest |= irLoopHeader(f, bs[k]);
      for (Block* p : bs[k]->preds) {
        u32 j = 0;
        while (j < bs.n && bs[j] != p)
          j++;
        if (j == bs.n)
          bs.push(p);
      }
      if (bs.n > MAXB + 1)
        return false;
    }
    return nest;
  }
  RIVR_NOINLINE bool analyzeNest(Block* h) {
    LoopTest lt;
    CountedLoop cl;
    if (h->rem || U.realign || (U.align && !U.alignOpt) || !headerTest(h, lt) || lt.cmp->imm ||
        !irMatchSingleLatch(f, h, cl, false) || cl.L == h || cl.L->succs.n != 1 || !smallNest(h, cl.L))
      return false;
    H = h;
    L = cl.L;
    cmp = lt.cmp;
    E = H->term()->tgt[0];
    X = lt.X;
    Vec<u8> in;
    Vec<Block*> all;
    irLoopBody(f, H, L, in, &all, &f->rpo);
    if (!in[E->id] || in[X->id] || (E->preds.n != 1 && !irLoopHeader(f, E)))
      return false;
    ri.assign(f->blocks.n, ~0u);
    for (Block* b : all) {
      if (b == H)
        continue;
      ri[b->id] = R.n;
      R.push(b);
      for (Block* s : b->succs)
        if (!in[s->id])
          return false;
    }
    every.assign(R.n, 1);
    u32 real = 0;
    for (Inst* x : H->insts)
      if (!x->dead && !dbg(x) && x != cmp && x != H->term() && x != lt.a && x->op != Op::Const)
        return false;
    for (Block* b : R) {
      bstart.push(seq.n);
      Inst* t = b->term();
      if (!t || (t->op != Op::Br && t->op != Op::CondBr && t->op != Op::Switch))
        return false;
      for (Inst* x : b->insts)
        if (!x->dead) {
          real += !dbg(x);
          seq.push(x);
        }
    }
    bstart.push(seq.n);
    if (real > MAXI)
      return false;
    for (Inst* x : seq)
      if (x->vol || isVecTy(x->ty) || (x->op >= Op::VLen && x->op <= Op::VSwap) ||
          (x->op == Op::Load || x->op == Op::Store ? offElem(M, x) : x != x->bb->term() && !dbg(x) && !isPure(x)))
        return false;
    P = H->preds.n == 2 ? H->preds[1 - cl.lk] : nullptr;
    if (!counter(lt, cl.lk))
      return false;
    role.assign(f->nextId, 0);
    diff.assign(f->nextId, 0);
    ranges.resize(f->nextId);
    ranged.assign(f->nextId, 0);
    dotDead.resize(f->nextId);
    pairs.resize(f->nextId);
    narrow.resize(f->nextId);
    needSplat.assign(f->nextId, 0);
    for (Inst* x : {iv, step, inc}) {
      role[x->id] = WORD;
      diff[x->id] = 1;
    }
    // from words down to lanes, a word's difference once known
    for (bool changed = true; changed;) {
      changed = false;
      for (Inst* x : seq) {
        if (constLike(x) || dbg(x) || x->op == Op::Store || x == x->bb->term() || role[x->id] == 1 || x == step || x == inc)
          continue;
        i64 d;
        u8 r = kind(x, d);
        if (r == WORD && role[x->id] == WORD && d != diff[x->id])
          r = 1;
        if (r == role[x->id])
          continue;
        role[x->id] = r;
        diff[x->id] = r == WORD ? d : 0;
        changed = true;
      }
    }
    return true;
  }
  // the lanes: floats of one type, or the narrowest integers that do
  RIVR_NOINLINE bool lanesFitNest() {
    u8 ty = IT_VOID;
    u32 widest = 0;
    bool some = false;
    for (Inst* x : seq) {
      i64 d;
      if (x->op == Op::CondBr || x->op == Op::Switch) {
        if (!same(x->args[0]))
          return false;
        continue;
      }
      bool store = x->op == Op::Store;
      if (dbg(x) || (!store && role[x->id] != 1))
        continue;
      if (store || x->op == Op::Load) {
        if (!word(x->args[0], d) || d != x->size)
          return false;
        widest = std::max(widest, (u32)x->size);
      }
      if (anyCmp(x->op))
        for (Inst* u : x->users)
          if (!dbg(u) && (u->op != Op::Select || u->args[1] == x || u->args[2] == x))
            return false;
      for (u32 a = store || x->op == Op::Load; a < x->args.n; a++) {
        Inst* y = x->args[a];
        if (!lanesOf(y) && !same(y))
          return false;
        if (!lanesOf(y) && !invariant(y))
          needSplat[y->id] = 1;
      }
      u8 t = store ? x->args[1]->ty : x->ty;
      if (ty != IT_VOID && t != ty && !anyCmp(x->op))
        return false;
      if (!anyCmp(x->op))
        ty = t;
      some |= !store && x->op != Op::Load && x->op != Op::Phi;
    }
    if (!some || !widest || (ty != IT_W && ty != IT_F32 && ty != IT_F64))
      return false;
    if (ty != IT_W) {
      lane = ty == IT_F32 ? IT_VF32 : IT_VF64;
      S = ty == IT_F32 ? 4 : 8;
      return opsFitNest();
    }
    for (S = widest; S <= M.wordBits / 8; S *= 2) {
      lane = laneType(S);
      if (opsFitNest())
        return true;
    }
    return false;
  }
  RIVR_NOINLINE bool opsFitNest() {
    if (!caps() || !lanesFit(S))
      return false;
    for (Inst* x : seq) {
      if (x->op == Op::Load || x->op == Op::Store) {
        bool vector = x->op == Op::Store || role[x->id] == 1;
        if (vector && x->size != S && (isVecFloat(lane) || x->size > S || !(caps() & VC_WIDEN)))
          return false;
      } else if (role[x->id] == 1 && x->op != Op::Phi &&
                 (x->op == Op::Bswap || !laneOp(x) || (shiftBy(x) && !countFits(x)))) {
        return false;
      }
    }
    return true;
  }
  // operations, a loop's body eight times those around it: a step's lanes
  // against as many steps; registers for the lanes at the fullest place
  RIVR_NOINLINE bool profitableNest() {
    u32 nlanes = (vbytes() ? vbytes() : 16) / S;
    i64 t;
    bool bound = tripBound(t);
    if (bound && t < (i64)nlanes)
      return false;
    struct Span {
      u32 lo, hi;
    };
    Vec<Span> loops;
    IdVec<u32> at, last;  // last: where a fold reads it
    Vec<u32> live;
    at.assign(f->nextId, ~0u);
    last.resize(f->nextId);
    for (u32 j = 0; j < seq.n; j++)
      at[seq[j]->id] = j;
    Inst *p, *q;
    for (u32 j = 0; j < seq.n && U.noSpill; j++)
      if (folded(seq[j], p, q))
        last[p->id] = last[q->id] = j;
    for (u32 r = 0; r < R.n; r++) {
      if (!irLoopHeader(f, R[r]))
        continue;
      // of one step: gone once unrolled
      LoopTest lt;
      bool once = false, test = headerTest(R[r], lt);
      for (u32 k = 0; test && k < lt.a->args.n; k++)
        once |= stepsKnown(lt.a->args[k], lt.b) == 1;
      if (once)
        return false;
      Vec<Block*> latches, body;
      Vec<u8> in;
      for (Block* p : R[r]->preds)
        if (irDominates(f, R[r], p))
          latches.push(p);
      irLoopBody(f, R[r], latches, in, &body);
      u32 hi = 0;
      // scalable: a loop without lanes may become a vector loop, which sets a length of its own
      bool lanes = vbytes();
      for (Block* b : body) {
        hi = std::max(hi, bstart[ri[b->id] + 1] - 1);
        for (Inst* x : b->insts)
          lanes |= !x->dead && role[x->id] == 1;
      }
      if (!lanes)
        return false;
      loops.push(Span{bstart[r], hi});
    }
    u64 scalar = 0, vector = 0;
    live.resize(seq.n);
    IdVec<u8> inv;
    inv.resize(f->nextId);
    u32 fixed = 2;  // for the selected instructions' temporaries
    for (u32 j = 0; j < seq.n; j++) {
      Inst* x = seq[j];
      if (dbg(x) || constLike(x))
        continue;
      u64 w = 1;
      for (const Span& l : loops)
        w *= l.lo <= j && j <= l.hi ? 8 : 1;
      scalar += w * nlanes;
      bool store = x->op == Op::Store, lanes = role[x->id] == 1;
      u32 c = 1;
      if (wide && lanes && x->op == Op::Load && x->size < S)
        return false;
      if ((store || (lanes && x->op == Op::Load)) && x->size < S)
        for (u32 z = x->size; z < S; z *= 2)
          c += U.widenCost;
      else if (lanes && (anyCmp(x->op) || x->op == Op::Select || (isExt(x) && !extIsLane(x)))) {
        c = 2;
        fixed++;
      } else if (lanes && x->op >= Op::DivS && x->op <= Op::RemU)
        c = 6;
      vector += w * c;
      for (u32 a = store; (store || lanes) && a < x->args.n && x->op != Op::Load; a++) {
        Inst* y = x->args[a];
        if (!invariant(y) || inv[y->id] || mulShift(x) >= 0 || (a && wordCount(x)))
          continue;
        inv[y->id] = 1;
        fixed++;
      }
      if (!lanes && !needSplat[x->id])
        continue;
      // to its last use, and to the end of loops around that but not around x
      u32 end = std::max(j, last[x->id]);
      for (Inst* u : x->users) {
        if (dbg(u) || !inLoop(u))
          continue;
        for (u32 a = 0; a < u->args.n; a++)
          if (u->args[a] == x)
            end = std::max(end, u->op == Op::Phi ? at[u->bb->preds[a]->term()->id] : at[u->id]);
      }
      for (bool more = true; more;) {
        more = false;
        for (const Span& l : loops)
          if (l.lo <= end && end < l.hi && !(l.lo <= j && j <= l.hi)) {
            end = l.hi;
            more = true;
          }
      }
      for (u32 k = j; k <= end; k++)
        live[k]++;
    }
    u32 peak = 0;
    for (u32 n : live)
      peak = std::max(peak, n);
    for (Inst* u : iv->users)
      if (!vbytes() && !dbg(u) && !inLoop(u))
        return false;
    for (copies = vbytes() ? COPIES : 1; copies > 1; copies /= 2)
      if (peak * copies + fixed <= U.regs && !(bound && t < (i64)(copies * nlanes)))
        break;
    return peak * copies + fixed <= U.regs && vector * 4 < scalar * 3;
  }
  RIVR_NOINLINE bool safe() {
    u32 steps = vbytes() / S * copies;
    for (u32 j = 0; j < seq.n; j++)
      for (u32 k = 0; seq[j]->op == Op::Store && k < seq.n; k++)
        if ((seq[k]->op == Op::Load || (seq[k]->op == Op::Store && k >= j)) && !apart(seq[j], seq[k], steps ? steps * seq[j]->size : ~0u))
          return false;
    return true;
  }
  // the reads of unchanging addresses in the loop at h, taken out of it; none where it writes
  RIVR_NOINLINE void readAhead(Block* h, Vec<Pair<Inst*, Block*>>& out) {
    CountedLoop cl;
    if (!irMatchSingleLatch(f, h, cl, false))
      return;
    Vec<u8> in;
    Vec<Block*> all;
    irLoopBody(f, h, cl.L, in, &all, &f->rpo);
    for (Block* b : all)
      for (Inst* x : b->insts)
        if (!x->dead && isMemEffect(x->op))
          return;
    for (Block* b : all)
      for (Inst* x : b->insts)
        if (!x->dead && x->op == Op::Load && !in[x->args[0]->bb->id]) {
          out.push(makePair(x, b));
          x->dead = true;
          x->bb = H;
        }
  }
  // whether an inner loop is a vector loop of many steps, maybe with reads ahead of it
  // (Opt::promotedCopy); those of unknown counts into counts
  RIVR_NOINLINE bool innerBetter() {
    bool better = false;
    auto vectors = [&](Block* b) {
      Vectorizer v(M, f, loops);
      if (!v.analyze(b) || !v.feasible() || !v.profitable())
        return false;
      if (!v.i0)  // entered from several blocks
        return true;
      i64 t = stepsKnown(v.i0, v.n);
      better |= t > (i64)many();
      if (t < 0 && invariant(v.i0) && invariant(v.n))
        counts.push(makePair(v.i0, v.n));
      return true;
    };
    auto linear = [&](Block* b) {
      Linear ln;
      if (!linearize(M, f, b, ln))
        return false;
      bool any = vectors(b);
      unlinearize(f, ln);
      if (counts.n && (counts.back().first->dead || counts.back().second->dead))
        counts.pop();
      return any;
    };
    for (u32 r = 0; r < R.n && wide && !better; r++) {
      if (!irLoopHeader(f, R[r]) || vectors(R[r]) || linear(R[r]))
        continue;
      Vec<Pair<Inst*, Block*>> ahead;
      readAhead(R[r], ahead);
      if (ahead.n && !vectors(R[r]))
        linear(R[r]);
      for (auto& a : ahead) {
        a.first->dead = false;
        a.first->bb = a.second;
      }
    }
    return better;
  }
  bool takes(Block* h) { return analyzeNest(h) && lanesFitNest() && profitableNest() && safe() && !innerBetter(); }
  u32 many() { return MANY * (vbytes() ? vbytes() : 16) / S; }
  // the steps from i to n where both are known, else -1
  static i64 stepsKnown(Inst* i, Inst* n) { return isC(i) && isC(n) && i->imm >= 0 && n->imm > i->imm ? n->imm - i->imm : -1; }

  Inst* w(Inst* x) { return !inLoop(x) || constLike(x) ? use(x, G) : words[x->id]; }
  Inst* vec(Inst* x) override { return lanesOf(x) ? vmap[x->id] : invariant(x) ? splat(x)
                                                                               : usplat[x->id]; }
  // the splat of word x of the body; scalable units may set their length for it
  RIVR_NOINLINE void splatWord(Block* b, Inst* x) {
    usplat[x->id] = make(b, Op::VSplat, vty(x), words[x->id]);
    if (!vbytes() && !U.exact)
      mkW(b, Op::VLen, curVl)->imm = S;
  }
  // vector q of x in block b
  RIVR_NOINLINE void lanesInst(Block* b, Inst* x, u32 q) {
    u32 n = vbytes() / S;
    Inst* vl = n ? k(b, n) : curVl;
    if (x->op == Op::Load || x->op == Op::Store) {
      Inst* a = w(x->args[0]);
      if (q)
        a = mkW(b, Op::Add, a, k(b, (i64)q * n * x->size));
      Inst* y = x->op == Op::Load ? mkV(b, Op::VLoad, a, vl) : make(b, Op::VStore, IT_VOID, a, vec(x->args[1]), vl);
      y->size = x->size;
      y->sign = x->op == Op::Load && x->sign;
      y->tc = x->tc;
      if (x->op == Op::Load)
        vmap[x->id] = y;
    } else if (anyCmp(x->op)) {
      masks[x->id] = cmpMask(b, x);
    } else {
      vmap[x->id] = isExt(x) ? ext(b, x) : x->op == Op::Select ? select(b, x)
                                                               : laneInst(b, x);
    }
  }
  // a loop of m vectors a step from header VH, entered with the counter at i,
  // while m vectors are left (scalable: any), then on to block out; the counter there
  RIVR_NOINLINE Inst* nestLoop(Inst* i, u32 m, Block* VH, Block* out) {
    Inst* vi = mkW(VH, Op::Phi);
    addArg(vi, i);
    for (u32 q = 0; q < m; q++) {
      vecs[q].assign(f->nextId, nullptr);
      cmps[q].assign(f->nextId, nullptr);
    }
    words.assign(f->nextId, nullptr);
    usplat.assign(f->nextId, nullptr);
    words[iv->id] = vi;
    cb.assign(f->blocks.n, nullptr);
    cb[H->id] = VH;
    Vec<Block*> made;
    for (u32 r = 0; r < R.n; r++)
      made.push(block());
    for (u32 r = 0; r < R.n; r++)
      cb[R[r]->id] = made[r];
    auto each = [&](auto fn) {
      for (u32 q = 0; q < m; q++) {
        std::swap(vmap, vecs[q]);
        std::swap(masks, cmps[q]);
        fn(q);
        std::swap(vmap, vecs[q]);
        std::swap(masks, cmps[q]);
      }
    };
    for (Block* b : R) {
      Block* nb = cb[b->id];
      curB = nb;
      if (b == E && !vbytes()) {
        curVl = mkW(nb, Op::VLen, mkW(nb, Op::Sub, w(n), vi));
        curVl->imm = S;
      }
      Vec<Inst*> late;  // phis whose splats follow them all
      for (Inst* x : b->insts) {
        if (x->dead || dbg(x) || constLike(x))
          continue;
        bool phi = x->op == Op::Phi;
        for (u32 j = 0; !phi && j < late.n; j++)
          splatWord(nb, late[j]);
        if (!phi)
          late.clear();
        if (x == b->term() && b == L) {
          br(nb, VH);
          continue;
        }
        if (x == b->term() || role[x->id] == WORD) {
          Inst* c = irCloneInst(f, x, nb, &cb, true);
          for (u32 a = 0; !phi && a < x->args.n; a++)
            addArg(c, w(x->args[a]));
          words[x->id] = c;
          if (needSplat[x->id] && phi)
            late.push(x);
          else if (needSplat[x->id])
            splatWord(nb, x);
          continue;
        }
        each([&](u32 q) {
          if (phi)
            vmap[x->id] = mkV(nb, Op::Phi);
          else
            lanesInst(nb, x, q);
        });
      }
      if (b != L)
        for (Block* s : b->succs)
          nb->succs.push(cb[s->id]);
      if (b != E)
        for (Block* s : b->preds)
          nb->preds.push(cb[s->id]);
    }
    for (Inst* x : seq) {
      if (x->op != Op::Phi)
        continue;
      if (role[x->id] == WORD)
        for (Inst* a : x->args)
          addArg(words[x->id], w(a));
      else
        each([&](u32) {
          for (Inst* a : x->args)
            addArg(vmap[x->id], vec(a));
        });
    }
    u32 by = m * vbytes() / S;
    Block* nl = cb[L->id];
    Inst* go = nl->insts.back();
    nl->insts.pop();
    addArg(vi, mkW(nl, Op::Add, vi, by ? k(nl, by) : curVl));
    nl->insts.push(go);
    Inst* c = by ? mkW(VH, Op::LeU, k(VH, by), mkW(VH, Op::Sub, w(n), vi)) : mkW(VH, cmp->op, vi, w(n));
    condbr(VH, c, cb[E->id], out);
    // the counter's last value where it is known: no steps left, no loop
    i64 t = stepsKnown(i, n);
    return t < 0 || !by ? vi : k(G, i->imm + t / by * by);
  }
  RIVR_NOINLINE void transformNest() {
    loc = H->term()->loc;
    preheader(true);
    pb = H->preds[0] == L ? 0 : 1;
    P = H->preds[1 - pb];
    i0 = iv->args[1 - pb];
    for (IdVec<Inst*>* v : {&vmap, &splats, &divisors, &masks, &inG})
      v->assign(f->nextId, nullptr);
    constsOut();
    G = block();
    moveEdge(f, P, H, G);
    for (Inst* x : seq)
      if (dbg(x))
        f->emitAt(G, G->insts.n, Op::DbgValue, IT_VOID, x->loc)->imm = x->imm;
    u32 one = vbytes() / S;
    // scalable: the loop is left for good
    Block* out = one ? H : X;
    i64 known = stepsKnown(i0, n);
    bool rest = copies > 1 && (known < 0 || known % (copies * one) >= one);
    Block *VH = block(), *V1 = rest ? block() : nullptr;
    Inst* start = w(i0);
    // the edges into the loops' heads first: their phis' first operands
    Inst* first = mkW(G, cmp->op, start, w(n));
    Inst* t = f->newInst(Op::CondBr, IT_VOID, G, loc, first);
    t->tgt[0] = VH;
    t->tgt[1] = out;
    edge(G, VH);
    edge(G, out);
    Inst* i = nestLoop(start, copies, VH, rest ? V1 : out);
    if (rest)
      i = nestLoop(i, 1, V1, out);
    if (one) {
      addArg(iv, start);
      addArg(iv, i);
    }
    for (Inst* x : X->insts)
      for (u32 k = 0, h = irEdgeFrom(X, H); !one && !x->dead && x->op == Op::Phi && k < 2; k++)
        addArg(x, x->args[h]);
    G->insts.push(t);
    if (counts.n) {
      Block* C = block();
      moveEdge(f, P, G, C);
      Inst* few = nullptr;
      for (auto& c : counts) {
        Inst* from = use(c.first, C);
        Inst* le = mkW(C, Op::LeU, mkW(C, Op::Sub, use(c.second, C), from), k(C, many()));
        few = few ? mkW(C, Op::And, few, le) : le;
      }
      addArg(iv, use(i0, C));
      condbr(C, few, G, H);
    }
    H->rem = true;
  }
};

}  // namespace

bool Opt::vectorize() {
  u32 regs = M->vec.regs;
  if (M->vec.halfRegs)
    for (Block* b : f->blocks)
      for (Inst* i : b->insts)
        if (!i->dead && ((i->op == Op::Load && i->ty == IT_F16) || (i->op == Op::Store && i->args[1]->ty == IT_F16)))
          M->vec.regs = M->vec.halfRegs;
  bool any = vectorizeLoops();
  M->vec.regs = regs;
  if (any)
    forgetDemand();
  return any;
}

// the loop at h in the narrowest lanes whose vectors fit the registers, of a body rolled up from copies
static bool vectorizeLoop(IRModule& m, IRFunc* f, Block* h, LoopHeaders& loops, u32 copies = 1) {
  u32 least = 0;
  do {
    Vectorizer v(m, f, loops);
    v.rolled = copies;
    v.least = least;
    if (!v.analyze(h))
      return false;
    if (v.feasible()) {
      if (!v.profitable())
        return false;
      v.transform();
      return true;
    }
    least = v.noRegs ? 2 * v.S : 0;
  } while (least);
  return false;
}

// the innermost loops with loops inside first: one around vectors is no
// candidate, so the dominators of before serve them all
bool Opt::vectorizeOuter(bool wide) {
  if (!hasLoops())
    return false;
  bool any = false;
  ensureDominators(f);
  Vec<Block*> heads;
  for (Block* b : f->rpo)
    if (b->preds.n >= 2 && irLoopHeader(f, b))
      heads.push(b);
  LoopHeaders loops(f, M->verifyIr);
  for (u32 k = heads.n > 1 ? heads.n : 0; k-- > 0;) {
    OuterLoop o(*M, f, loops, wide);
    const u32 blocks = f->blocks.n;
    bool take = o.takes(heads[k]);
    if (take && f->blocks.n == blocks && o.E->preds.n > 1)
      splitEdge(o.E, irEdgeFrom(o.E, heads[k]));
    if (f->blocks.n != blocks) {
      // blocks ahead of inner loops now, also by innerBetter(): once more with them
      ensureDominators(f);
      k += take;
    } else if (take) {
      o.transformNest();
      any = true;
    }
  }
  if (any && !wide) {
    forgetDemand();
    irCleanup(f, false);
  }
  return any;
}

bool Opt::vectorizeLoops() {
  IRModule& m = *M;
  Opt& o = *this;
  if (!(m.features & FT_VEC) || !m.vec.regs)
    return false;
  bool anyMultiPred = false;
  for (Block* b : f->blocks)
    anyMultiPred |= b->preds.n >= 2;
  Vec<Block*> heads;
  LoopHeaders loops(f, m.verifyIr);
  if (anyMultiPred)
    for (Block* b : f->blocks)
      if (loops.is(b, true))
        heads.push(b);
  bool any = false;
  u64 epoch = f->cfgEpoch;  // of heads
  for (u32 hi = 0; hi < heads.n; hi++) {
    Block* h = heads[hi];
    if (f->cfgEpoch != epoch && !loops.is(h, true))
      continue;
    if (vectorizeLoop(m, f, h, loops)) {
      any = true;
      continue;
    }
    // pointers and further counters as functions of one counter
    Linear ln;
    bool lin = linearize(m, f, h, ln);
    if (lin && vectorizeLoop(m, f, h, loops)) {
      any = true;
      continue;
    }
    bool copy = o.promotable(h);
    if (lin)
      unlinearize(f, ln);
    // a value kept in memory in a register, in a copy of the loop
    Inst* enter = nullptr;
    if (Block* c = copy ? o.promotedCopy(h, enter) : nullptr) {
      Linear lc;
      if (vectorizeLoop(m, f, c, loops) || (linearize(m, f, c, lc) && vectorizeLoop(m, f, c, loops))) {
        enter->imm = 0;
        h->rem = any = true;
        continue;
      }
    }
    if (enter) {
      o.foldBranches();
      irCleanup(f, false);
      loops.compute();
      if (!loops.is(h, true))
        continue;
    }
    // a loop unrolled by hand, rolled up again for the vector loop
    Rerolled r;
    if (!reroll(m, f, h, r))
      continue;
    any = true;
    if (!vectorizeLoop(m, f, r.head, loops, r.copies))
      unreroll(f, r);
  }
  if (any)
    lowerVectors();
  return any;
}

void Opt::lowerVectors() {
  factorVecLinear(*M, f);
  irCleanup(f);
  lowerWordVectors(*M, f);
}

// search loops on units with integer lane compares, once the loops that
// constant data decides (printf's format) are unfolded
bool Opt::vectorizeSearches() {
  bool cmp = false;
  for (u32 k = 0; k <= IT_V64 - IT_V8; k++)
    cmp |= (M->vec.caps[k] & VC_CMP) != 0;
  if (!(M->features & FT_VEC) || !M->vec.regs || !cmp || !hasLoops())
    return false;
  auto head = [&](Block* h) { return h->preds.n >= 2 && irLoopHeader(f, h); };
  ensureDominators(f);
  Vec<Block*> heads;
  for (Block* b : f->blocks)
    if (head(b))
      heads.push(b);
  bool any = false;
  for (Block* h : heads) {
    if (any) {
      ensureDominators(f);
      if (h->id >= f->blocks.n || f->blocks[h->id] != h || !head(h))
        continue;
    }
    EarlyExit e(*this, *M, f);
    if (e.analyze(h)) {
      e.transform();
      any = true;
    }
  }
  if (any) {
    lowerVectors();
    forgetDemand();
  }
  return any;
}

namespace {

// SLP (Larsen & Amarasinghe, PLDI 2000) extends f32 vectors to their
// integer consumers. The bottom-up 2-wide f64 vectorizer below
// seeds from adjacent f64 store pairs in a basic block, builds isomorphic
// 2-lane trees (handling splats, adjacent/swapped loads, and opposite-sign
// FAdd/FSub pairs over FMul), and emits VLoad/VStore/VSplat/VPack/VSwap
// when the cost model shows net savings.
struct SLP {
  IRModule& M;
  IRFunc* f;
  Block* B = nullptr;
  Vec<u32> pos, seg;
  Vec<i32> liveTo;  // liveVecs of the positions, empty: not computed
  Vec<Inst*> segStart;
  u32 curSeg = 0;
  bool domReady = false, loopsReady = false;
  Vec<Block*> loopHdr;
  Block* curLoopHdr = nullptr;
  Vec<u8> curLoopIn;  // curLoopHdr's loop body, kept while the CFG stays (inHdr, inEpoch)
  Block* inHdr = nullptr;
  u64 inEpoch = 0;

  void ensureLoops() {
    if (loopsReady)
      return;
    loopsReady = true;
    if (!domReady) {
      ensureDominators(f);
      domReady = true;
    }
    loopHdr.assign(f->blocks.n, nullptr);
    Vec<u8> in;
    for (Block* h : f->blocks) {
      if (!collectHeaderLoop(f, h, in))
        continue;
      for (Block* b : f->blocks)
        if (in[b->id] && (!loopHdr[b->id] || irDominates(f, loopHdr[b->id], h)))
          loopHdr[b->id] = h;
    }
  }

  using Addr = ScaledAddr;

  static constexpr u32 BYTES = SLP_BYTES;
  Arena mem;  // the block's groups of curW values
  RIVR_NOINLINE Inst** group() { return (Inst**)mem.alloc(curW * sizeof(Inst*), alignof(Inst*)); }
  RIVR_NOINLINE Inst** operands(Inst* const* vs, u32 a) {
    Inst** g = group();
    for (u32 k = 0; k < curW; k++)
      g[k] = vs[k]->args[a];
    return g;
  }
  Inst** pair(Inst* a, Inst* b) {
    Inst** g = group();
    g[0] = a;
    g[1] = b;
    return g;
  }
  struct Bundle {
    Inst* const* v;
    u8 vecTy;
    Inst* vec;
  };
  Vec<Bundle> bundleMap;
  struct PermCache {
    const u8* perm;
    Inst* v;
  };
  Vec<PermCache> permCache;
  Block* curPre = nullptr;
  u8 curScalarTy = IT_F64, curVecTy = IT_VF64, curElemBytes = 8, curW = 2;

  enum NKind : u8 { N_REUSE,
                    N_REUSE_SWAP,
                    N_PERM,
                    N_SPLAT,
                    N_LOAD,
                    N_LOAD_SWAP,
                    N_OP,
                    N_ADDSUB,
                    N_PACK };
  struct Node {
    NKind k;
    Inst* const* v;
    Op op = Op::Const;
    i32 left = -1, right = -1;
    Inst* reused = nullptr;
    Inst* negSrc = nullptr;
    bool sub0 = false;
    const u8* perm = nullptr;
    Inst* emitted = nullptr;
  };
  Vec<Node> nodes;

  SLP(IRModule& m, IRFunc* fn) : M(m), f(fn) {}

  static bool isC(Inst* x) { return x->op == Op::Const; }

  RIVR_NOINLINE void reindex() {
    pos.resize(f->nextId);
    seg.resize(f->nextId);
    segStart.clear();
    segStart.push(nullptr);
    liveTo.clear();
    u32 s = 0;
    for (u32 k = 0; k < B->insts.n; k++) {
      Inst* m = B->insts[k];
      pos[m->id] = k;
      seg[m->id] = s;
      if (!m->dead && (isMemBarrier(m->op) || m->op == Op::SlotEnd || m->vol)) {
        s++;
        segStart.push(m);
      }
    }
  }

  static bool adjacentAt(const Addr& a, const Addr& b, i64 delta) {
    return sameObject(a.base, b.base) && a.idx == b.idx && a.sh == b.sh && (u64)b.off - (u64)a.off == (u64)delta;
  }

  bool mayAlias(Inst* a, u32 szA, u8 tcA, Inst* b, u32 szB, u8 tcB) const {
    return mayAliasBlock(M, B, a, szA, tcA, b, szB, tcB);
  }

  // whether any instruction strictly between lo and hi blocks moving acc across it
  RIVR_NOINLINE bool memBlocked(u32 lo, u32 hi, Inst* acc, bool accIsStore, Inst* const* skip = nullptr, u32 nskip = 0) const {
    for (u32 k = lo + 1; k < hi; k++) {
      Inst* m = B->insts[k];
      if (m->dead)
        continue;
      bool ignored = false;
      for (u32 s = 0; s < nskip; s++)
        if (skip[s] == m) {
          ignored = true;
          break;
        }
      if (ignored)
        continue;
      if (isMemBarrier(m->op) || m->op == Op::SlotEnd || m->vol)
        return true;
      bool isSt = m->op == Op::Store || m->op == Op::VStore;
      bool isLd = m->op == Op::Load || m->op == Op::VLoad;
      if (isSt || (accIsStore && isLd)) {
        u32 msz = irAccessBytes(m);
        u8 tc = accIsStore && isSt ? (u8)TC_ANY : m->tc;
        if (!msz || mayAlias(acc->args[0], acc->size, acc->tc, m->args[0], msz, tc))
          return true;
      }
    }
    return false;
  }

  RIVR_NOINLINE bool canGroupLoads(Inst* const* ls) const {
    for (u32 k = 0; k < curW; k++) {
      Inst* l = ls[k];
      if (l->op != Op::Load || l->dead || l->vol || offElem(M, l) || l->ty != curScalarTy || l->size != curElemBytes || l->bb != B ||
          seg[l->id] != curSeg)
        return false;
      for (u32 j = 0; j < k; j++)
        if (ls[j] == l)
          return false;
    }
    Addr a0 = decomposeScaledAddr(ls[0]->args[0]);
    if (a0.base && a0.base->op == Op::Slot && curSeg && segStart[curSeg] && isCall(segStart[curSeg]->op))
      for (Inst* ca : segStart[curSeg]->args)
        if (ca == a0.base)
          return false;
    for (u32 k = 1; k < curW; k++)
      if (!adjacentAt(a0, decomposeScaledAddr(ls[k]->args[0]), (i64)(k * curElemBytes)))
        return false;
    u32 firstPos = pos[ls[0]->id];
    for (u32 k = 1; k < curW; k++)
      if (pos[ls[k]->id] < firstPos)
        firstPos = pos[ls[k]->id];
    if (ls[0]->args[0]->bb == B && pos[ls[0]->args[0]->id] >= firstPos)
      return false;
    for (u32 k = 0; k < curW; k++)
      if (pos[ls[k]->id] > firstPos && memBlocked(firstPos, pos[ls[k]->id], ls[k], false, ls, curW))
        return false;
    return true;
  }

  RIVR_NOINLINE bool canGroupStores(Inst* const* ss) const {
    Addr a0 = decomposeScaledAddr(ss[0]->args[0]);
    for (u32 k = 1; k < curW; k++)
      if (!adjacentAt(a0, decomposeScaledAddr(ss[k]->args[0]), (i64)(k * curElemBytes)))
        return false;
    u32 lastPos = pos[ss[0]->id];
    for (u32 k = 1; k < curW; k++)
      if (pos[ss[k]->id] > lastPos)
        lastPos = pos[ss[k]->id];
    if (ss[0]->args[0]->bb == B && pos[ss[0]->args[0]->id] >= lastPos)
      return false;
    for (u32 k = 0; k < curW; k++)
      if (pos[ss[k]->id] < lastPos && memBlocked(pos[ss[k]->id], lastPos, ss[k], true, ss, curW))
        return false;
    return true;
  }

  RIVR_NOINLINE bool sameBundle(Inst* const* a, Inst* const* b) const {
    for (u32 k = 0; k < curW; k++)
      if (a[k] != b[k])
        return false;
    return true;
  }

  RIVR_NOINLINE Inst* findBundle(Inst* const* vs, u32 maxPos = ~0u) const {
    for (const Bundle& p : bundleMap)
      if (p.vecTy == curVecTy && p.vec->id < seg.n && seg[p.vec->id] == curSeg &&
          (maxPos == ~0u || (p.vec->id < pos.n && pos[p.vec->id] < maxPos)) && sameBundle(p.v, vs))
        return p.vec;
    return nullptr;
  }

  RIVR_NOINLINE bool findPermBundle(Inst* const* vs, u8* perm, Inst*& vec, i32& nodeIdx, u32 maxPos) const {
    if (curW < 4 || M.vec.perm < BYTES)
      return false;
    auto match = [&](Inst* const* src) {
      for (u32 k = 0; k < curW; k++) {
        u32 j = 0;
        while (j < curW && src[j] != vs[k])
          j++;
        if (j == curW)
          return false;
        perm[k] = (u8)j;
      }
      return true;
    };
    for (const Bundle& p : bundleMap)
      if (p.vecTy == curVecTy && p.vec->id < seg.n && seg[p.vec->id] == curSeg &&
          (maxPos == ~0u || (p.vec->id < pos.n && pos[p.vec->id] < maxPos)) && match(p.v)) {
        vec = p.vec;
        nodeIdx = -1;
        return true;
      }
    for (u32 i = 0; i < nodes.n; i++)
      if (match(nodes[i].v)) {
        vec = nullptr;
        nodeIdx = (i32)i;
        return true;
      }
    return false;
  }

  RIVR_NOINLINE Inst* permCtl(const u8* perm, const Loc& loc) {
    for (const PermCache& pc : permCache)
      if (std::equal(perm, perm + curW, pc.perm))
        return pc.v;
    u32 bytes = M.vec.bytes ? M.vec.bytes : M.vec.perm;
    u32 align = M.vec.align > bytes ? M.vec.align : bytes;
    Vec<u8> data;
    data.reserve(bytes);
    for (u32 rep = 0; rep < bytes / BYTES; rep++)
      for (u32 k = 0; k < curW; k++)
        for (u32 b = 0; b < curElemBytes; b++)
          data.push((u8)(perm[k] * curElemBytes + b));
    u32 gi = rodataGlobal(M, std::move(data), align, ".Lvperm");
    Block* at = curPre ? curPre : B;
    Inst* g = f->newInst(Op::Global, IT_W, at, loc);
    g->imm = gi;
    Inst* cb = f->newInst(Op::Const, IT_W, at, loc);
    cb->imm = bytes;
    Inst* ld = f->newInst(Op::VLoad, IT_V8, at, loc, g, cb);
    ld->size = 1;
    ld->aux = 2;
    if (curPre) {
      u32 p = curPre->insts.n - 1;
      curPre->insts.insert(p++, g);
      curPre->insts.insert(p++, cb);
      curPre->insts.insert(p, ld);
    } else {
      insertAfter(segStart[curSeg], g);
      insertAfter(g, cb);
      insertAfter(cb, ld);
    }
    permCache.push(PermCache{perm, ld});
    return ld;
  }

  RIVR_NOINLINE bool pairableOp(Op o) const {
    u32 cap = M.vec.caps[curVecTy - IT_V8];
    if (isVecFloat(curVecTy)) {
      switch (o) {
      case Op::FAdd:
      case Op::FSub: return (cap & VC_FADD) != 0;
      case Op::FMul: return (cap & VC_FMUL) != 0;
      case Op::FDiv: return (cap & VC_FDIV) != 0;
      case Op::FNeg:
      case Op::FAbs: return (cap & VC_FLOAT) != 0;
      case Op::FSqrt: return (cap & VC_FSQRT) != 0;
      case Op::FMin:
      case Op::FMax: return M.minMax && (cap & VC_FMIN) != 0;
      default: return false;
      }
    }
    switch (o) {
    case Op::Add:
    case Op::Sub: return (cap & VC_ADD) != 0;
    case Op::And:
    case Op::Or:
    case Op::Xor:
    case Op::Not: return (cap & VC_LOGIC) != 0;
    case Op::Mul: return (cap & VC_MUL) != 0;
    case Op::Shl: return (cap & VC_SHL) != 0;
    case Op::ShrL: return curElemBytes == M.wordBits / 8 && (cap & VC_SHRL) != 0;
    case Op::ShrA: return curElemBytes == M.wordBits / 8 && (cap & VC_SHRA) != 0;
    case Op::RotL:
    case Op::RotR:
      return curVecTy == IT_V32 && vecOp(M, o, curVecTy);
    default: return false;
    }
  }

  static bool isUnaryOp(Op o) {
    return o == Op::FNeg || o == Op::FAbs || o == Op::FSqrt || o == Op::Not;
  }
  static bool isShiftOp(Op o) {
    return o == Op::Shl || o == Op::ShrL || o == Op::ShrA || o == Op::RotL || o == Op::RotR;
  }
  static bool isCommutOp(Op o) {
    return o == Op::FAdd || o == Op::FMul ||
           o == Op::Add || o == Op::Mul || o == Op::And || o == Op::Or || o == Op::Xor;
  }

  static constexpr u32 MAX_NODES = 256;

  RIVR_NOINLINE static Node makeNode(NKind k, Inst* const* vs, Op op = Op::Const, i32 l = -1, i32 r = -1) {
    Node n{};
    n.k = k;
    n.v = vs;
    n.op = op;
    n.left = l;
    n.right = r;
    return n;
  }

  RIVR_NOINLINE i32 build(Inst* const* vs, u32 depth, i32& sc, i32& vc, u32 maxPos) {
    if (nodes.n >= MAX_NODES)
      return -1;
    if (Inst* r = findBundle(vs, maxPos)) {
      Node n = makeNode(N_REUSE, vs);
      n.reused = r;
      nodes.push(n);
      return (i32)nodes.n - 1;
    }
    if (curW == 2) {
      Inst** sw = pair(vs[1], vs[0]);
      if (Inst* r = findBundle(sw, maxPos)) {
        Node n = makeNode(N_REUSE_SWAP, vs);
        n.reused = r;
        vc += 1;
        nodes.push(n);
        return (i32)nodes.n - 1;
      }
    }
    for (u32 k = 0; k < nodes.n; k++)
      if (sameBundle(nodes[k].v, vs))
        return (i32)k;
    bool allSame = true;
    for (u32 k = 1; k < curW; k++)
      allSame &= vs[k] == vs[0];
    if (allSame) {
      vc += vs[0]->bb == B ? 1 : 0;
      nodes.push(makeNode(N_SPLAT, vs));
      return (i32)nodes.n - 1;
    }
    u8* perm = (u8*)mem.alloc(curW, 1);
    Inst* pVec = nullptr;
    i32 pNode = -1;
    if (findPermBundle(vs, perm, pVec, pNode, maxPos)) {
      Node n = makeNode(N_PERM, vs, Op::Const, pNode, -1);
      n.reused = pVec;
      n.perm = perm;
      vc += 1;
      nodes.push(n);
      return (i32)nodes.n - 1;
    }
    if (canGroupLoads(vs)) {
      // A shared load can survive alongside the vector load for its scalar users.
      for (u32 k = 0; k < curW; k++)
        sc += singleUse(vs[k]) != nullptr;
      vc += 1;
      nodes.push(makeNode(N_LOAD, vs));
      return (i32)nodes.n - 1;
    }
    if (curW == 2) {
      Inst** sw = pair(vs[1], vs[0]);
      if (canGroupLoads(sw)) {
        i32 ld = build(sw, depth, sc, vc, maxPos);
        if (ld < 0 || nodes.n >= MAX_NODES)
          return -1;
        Node n = makeNode(N_LOAD_SWAP, vs);
        n.left = ld;
        vc += 1;
        nodes.push(n);
        return (i32)nodes.n - 1;
      }
    }
    bool allInB = true;
    for (u32 k = 0; k < curW; k++)
      allInB &= vs[k]->bb == B && seg[vs[k]->id] == curSeg;
    if (depth && allInB) {
      Op op = vs[0]->op;
      bool sameOp = pairableOp(op);
      for (u32 k = 1; k < curW && sameOp; k++)
        sameOp &= vs[k]->op == op && ((op != Op::FMin && op != Op::FMax) || vs[k]->imm == vs[0]->imm);
      if (sameOp) {
        if (isUnaryOp(op)) {
          i32 l = build(operands(vs, 0), depth - 1, sc, vc, maxPos);
          if (l < 0 || nodes.n >= MAX_NODES)
            return -1;
          sc += (i32)curW;
          vc += 1;
          nodes.push(makeNode(N_OP, vs, op, l, -1));
          return (i32)nodes.n - 1;
        }
        if (isShiftOp(op)) {
          Inst* sh = vs[0]->args[1];
          bool isRot = op == Op::RotL || op == Op::RotR;
          bool ok = isC(sh) && (u64)sh->imm < curElemBytes * 8 && (!isRot || vs[0]->imm == (i64)(curElemBytes * 8));
          for (u32 k = 1; k < curW && ok; k++) {
            Inst* sk = vs[k]->args[1];
            ok &= isC(sk) && sk->imm == sh->imm && (!isRot || vs[k]->imm == (i64)(curElemBytes * 8));
          }
          if (ok) {
            i32 l = build(operands(vs, 0), depth - 1, sc, vc, maxPos);
            if (l < 0 || nodes.n >= MAX_NODES)
              return -1;
            sc += (i32)curW;
            vc += isRot ? (i32)vecOp(M, op, curVecTy) : 1;
            Node n = makeNode(N_OP, vs, op, l, -1);
            n.negSrc = sh;
            nodes.push(n);
            return (i32)nodes.n - 1;
          }
        } else {
          Inst **a = operands(vs, 0), **b = operands(vs, 1);
          if (isCommutOp(op)) {
            if (curW == 2) {
              auto pairLd = [&](Inst* x0, Inst* x1) {
                return canGroupLoads(pair(x0, x1)) || canGroupLoads(pair(x1, x0));
              };
              auto score = [&](Inst* x0, Inst* x1, Inst* y0, Inst* y1) {
                i32 s = 0;
                s += (x0 == x1) * 3 + (y0 == y1) * 3;
                s += pairLd(x0, x1) * 2 + pairLd(y0, y1) * 2;
                return s;
              };
              if (score(a[0], b[1], b[0], a[1]) > score(a[0], a[1], b[0], b[1]))
                std::swap(a[1], b[1]);
            } else {
              Addr la0 = a[0]->op == Op::Load ? decomposeScaledAddr(a[0]->args[0]) : Addr{};
              Addr lb0 = b[0]->op == Op::Load ? decomposeScaledAddr(b[0]->args[0]) : Addr{};
              auto laneScore = [&](Inst* x, Inst* ref, const Addr& refA, u32 k) {
                i32 s = 0;
                if (x == ref)
                  s += 3;
                if (x->op == Op::Load && ref->op == Op::Load &&
                    adjacentAt(refA, decomposeScaledAddr(x->args[0]), (i64)(k * curElemBytes)))
                  s += 4;
                if (x->op == ref->op && x->bb == B)
                  s += 1;
                return s;
              };
              for (u32 k = 1; k < curW; k++)
                if (laneScore(b[k], a[0], la0, k) + laneScore(a[k], b[0], lb0, k) >
                    laneScore(a[k], a[0], la0, k) + laneScore(b[k], b[0], lb0, k))
                  std::swap(a[k], b[k]);
            }
          }
          i32 l = build(a, depth - 1, sc, vc, maxPos);
          if (l < 0)
            return -1;
          i32 r = build(b, depth - 1, sc, vc, maxPos);
          if (r < 0 || nodes.n >= MAX_NODES)
            return -1;
          sc += (i32)curW;
          vc += 1;
          nodes.push(makeNode(N_OP, vs, op, l, r));
          return (i32)nodes.n - 1;
        }
      }
      // opposite-sign FAdd/FSub over FMul with a shared factor (complex multiply)
      if (curW == 2 && curVecTy == IT_VF64 &&
          ((vs[0]->op == Op::FSub && vs[1]->op == Op::FAdd) || (vs[0]->op == Op::FAdd && vs[1]->op == Op::FSub))) {
        bool sub0 = vs[0]->op == Op::FSub;
        Inst *a0 = vs[0]->args[0], *b0 = vs[0]->args[1];
        Inst *a1 = vs[1]->args[0], *b1 = vs[1]->args[1];
        // try both commutations of the FAdd lane
        for (u32 flip = 0; flip < 2; flip++) {
          if (flip) {
            if (sub0)
              std::swap(a1, b1);
            else
              std::swap(a0, b0);
          }
          if (b0->op == Op::FMul && b1->op == Op::FMul && b0->bb == B && b1->bb == B) {
            Inst *c = nullptr, *z0 = nullptr, *z1 = nullptr;
            for (u32 i = 0; i < 2 && !c; i++)
              for (u32 j = 0; j < 2 && !c; j++)
                if (b0->args[i] == b1->args[j]) {
                  c = b0->args[i];
                  z0 = b0->args[1 - i];
                  z1 = b1->args[1 - j];
                }
            if (c) {
              i32 l = build(pair(a0, a1), depth - 1, sc, vc, maxPos);
              if (l < 0)
                return -1;
              i32 r = build(pair(z0, z1), depth - 1, sc, vc, maxPos);
              if (r < 0 || nodes.n >= MAX_NODES)
                return -1;
              sc += 4;
              vc += 2 + (c->bb == B ? 2 : 0);
              Node n = makeNode(N_ADDSUB, vs, Op::FAdd, l, r);
              n.negSrc = c;
              n.sub0 = sub0;
              nodes.push(n);
              return (i32)nodes.n - 1;
            }
          }
        }
      }
    }
    if (nodes.n >= MAX_NODES)
      return -1;
    bool hoisted = curLoopHdr != nullptr;
    for (u32 k = 0; k < curW && hoisted; k++)
      hoisted &= vs[k]->op == Op::Const || (vs[k]->bb->id < curLoopIn.n && !curLoopIn[vs[k]->bb->id]);
    bool isInt = curScalarTy == IT_W;
    vc += curW == 4 ? (hoisted ? 2 : isInt ? 10
                                           : 6)
                    : (hoisted ? 0 : isInt ? 2
                                           : 1);
    nodes.push(makeNode(N_PACK, vs));
    return (i32)nodes.n - 1;
  }

  u32 indexOf(Inst* x) const { return Opt::indexOf(B, x); }

  RIVR_NOINLINE Inst* newInst(Op op, u8 ty, const Loc& loc) { return f->newInst(op, ty, B, loc); }
  RIVR_NOINLINE Inst* newInst(Op op, u8 ty, const Loc& loc, Inst* a) { return f->newInst(op, ty, B, loc, a); }
  RIVR_NOINLINE Inst* newInst(Op op, u8 ty, const Loc& loc, Inst* a, Inst* b) { return f->newInst(op, ty, B, loc, a, b); }
  RIVR_NOINLINE Inst* newInst(Op op, u8 ty, const Loc& loc, Inst* a, Inst* b, Inst* c) { return f->newInst(op, ty, B, loc, a, b, c); }

  RIVR_NOINLINE void insertAfter(Inst* after, Inst* x) {
    u32 idx = 0;
    while (idx < B->insts.n && B->insts[idx]->op == Op::Phi)
      idx++;
    if (after && after->bb == B) {
      u32 p = indexOf(after) + 1;
      if (p > idx)
        idx = p;
    }
    B->insts.insert(idx, x);
  }

  void insertBefore(Inst* before, Inst* x) { B->insts.insert(indexOf(before), x); }

  RIVR_NOINLINE Inst* latest(Inst* a, Inst* b) const {
    bool inA = a && a->bb == B, inB = b && b->bb == B;
    if (!inA)
      return inB ? b : nullptr;
    if (!inB)
      return a;
    return indexOf(a) >= indexOf(b) ? a : b;
  }

  RIVR_NOINLINE Inst* latestN(Inst* const* xs) const {
    Inst* best = nullptr;
    for (u32 k = 0; k < curW; k++)
      best = latest(best, xs[k]);
    return best;
  }

  RIVR_NOINLINE Inst* afterInSeg(Inst* x) const {
    if (x && x->bb == B && x->id < seg.n && seg[x->id] == curSeg)
      return x;
    return segStart[curSeg];
  }

  RIVR_NOINLINE Inst* emit(i32 idx) {
    Node& n = nodes[(u32)idx];
    if (n.emitted)
      return n.emitted;
    Loc loc = n.v[0]->loc;
    Inst* res = nullptr;
    switch (n.k) {
    case N_REUSE: res = n.reused; break;
    case N_REUSE_SWAP:
      res = newInst(Op::VSwap, curVecTy, loc, n.reused);
      insertAfter(n.reused, res);
      break;
    case N_PERM: {
      Inst* src = n.reused ? n.reused : emit(n.left);
      Inst* ctl = permCtl(n.perm, loc);
      res = newInst(Op::VPerm, curVecTy, loc, src, ctl);
      insertAfter(latest(src, ctl), res);
      break;
    }
    case N_SPLAT:
      res = newInst(Op::VSplat, curVecTy, loc, n.v[0]);
      insertAfter(afterInSeg(n.v[0]), res);
      break;
    case N_LOAD: {
      Inst* first = n.v[0];
      u32 fp = indexOf(first);
      u8 tc = n.v[0]->tc;
      for (u32 k = 1; k < curW; k++) {
        u32 p = indexOf(n.v[k]);
        if (p < fp) {
          fp = p;
          first = n.v[k];
        }
        if (n.v[k]->tc != tc)
          tc = TC_ANY;
      }
      Inst* cw = newInst(Op::Const, IT_W, loc);
      cw->imm = curW;
      res = newInst(Op::VLoad, curVecTy, loc, n.v[0]->args[0], cw);
      res->size = curElemBytes;
      res->tc = tc;
      insertBefore(first, cw);
      insertBefore(first, res);
      break;
    }
    case N_LOAD_SWAP: {
      Inst* ld = emit(n.left);
      res = newInst(Op::VSwap, curVecTy, loc, ld);
      insertAfter(ld, res);
      break;
    }
    case N_OP: {
      Inst* l = emit(n.left);
      Inst* r = isShiftOp(n.op) ? n.negSrc : (n.right >= 0 ? emit(n.right) : nullptr);
      res = newInst(n.op, curVecTy, loc, l, r);
      if (n.op == Op::RotL || n.op == Op::RotR)
        res->imm = curElemBytes * 8u;
      else if (n.op == Op::FMin || n.op == Op::FMax)
        res->imm = n.v[0]->imm;
      if (M.vec.width(curVecTy) > std::max<u32>(curW * curElemBytes, 16) && isLaneOp(n.op))
        res->size = (u8)(curW * curElemBytes);
      insertAfter(latest(l, r), res);
      break;
    }
    case N_ADDSUB: {
      Inst* l = emit(n.left);
      Inst* r = emit(n.right);
      Inst* negC = newInst(Op::FNeg, IT_F64, loc, n.negSrc);
      insertAfter(afterInSeg(n.negSrc), negC);
      Inst* vc = newInst(Op::VPack, IT_VF64, loc, n.sub0 ? negC : n.negSrc, n.sub0 ? n.negSrc : negC);
      insertAfter(negC, vc);
      Inst* prod = newInst(Op::FMul, IT_VF64, loc, vc, r);
      insertAfter(latest(vc, r), prod);
      res = newInst(Op::FAdd, IT_VF64, loc, l, prod);
      insertAfter(latest(l, prod), res);
      break;
    }
    case N_PACK: {
      res = newInst(Op::VPack, curVecTy, loc);
      for (u32 k = 0; k < curW; k++)
        addArg(res, n.v[k]);
      insertAfter(afterInSeg(latestN(n.v)), res);
      break;
    }
    }
    if (res->id >= seg.n)
      seg.resize(f->nextId);
    seg[res->id] = curSeg;
    nodes[(u32)idx].emitted = res;
    if (n.k != N_REUSE)
      bundleMap.push(Bundle{n.v, curVecTy, res});
    return res;
  }

  RIVR_NOINLINE static Inst* singleUse(Inst* x) {
    Inst* use = nullptr;
    for (Inst* u : x->users)
      if (u->op != Op::DbgValue) {
        if (use)
          return nullptr;
        use = u;
      }
    return use;
  }

  // Extend a vector producer across a private temporary to its scalar
  // consumers. The destination stores may be in any order, even overlapping.
  RIVR_NOINLINE bool convertSlot(Inst* st) {
    Inst *slot = st->args[0], *v = st->args[1], *vl = st->args.back();
    if (st->imm || st->vol || st->size != 4 || !isC(vl) || vl->imm != M.vec.bytes / 4 ||
        f->slots[slot->imm].size != M.vec.bytes || !fitsI32(v))
      return false;
    Vec<Inst*> loads, results;
    loads.assign((u32)vl->imm, nullptr);
    auto load = [&](Inst* l, u32 k) {
      if (l->op != Op::Load || l->ty != IT_F32 || l->vol || l->size != 4 || l->bb != B ||
          pos[l->id] <= pos[st->id] || loads[k])
        return false;
      loads[k] = l;
      return true;
    };
    for (Inst* u : slot->users) {
      if (u == st || u->op == Op::DbgValue)
        continue;
      if (u->op == Op::Add && u->args[0] == slot && isC(u->args[1])) {
        u64 off = (u64)u->args[1]->imm;
        if (off >= M.vec.bytes || off % 4)
          return false;
        for (Inst* l : u->users)
          if (l->op != Op::DbgValue && !load(l, (u32)off / 4))
            return false;
      } else if (!load(u, 0))
        return false;
    }

    bool adjust = false, extract = M.vec.caps[IT_V16 - IT_V8] & VC_EXTRACT;
    for (Inst* l : loads) {
      Inst* c = l ? singleUse(l) : nullptr;
      if (!c || c->op != Op::FToI || !c->sign || c->imm || c->ty != IT_W || c->bb != B)
        return false;
      Inst* r = c;
      for (Inst* u : c->users)
        if (decrementNegative(u) && u->args[2] == c)
          r = u;
      if (r != c) {
        if (r->args[0]->args[0] != c || singleUse(r->args[0]) != r || singleUse(r->args[1]) != r)
          return false;
        for (Inst* u : c->users)
          if (u->op != Op::DbgValue && u != r && u != r->args[0] && u != r->args[1])
            return false;
      }
      if (results.n && adjust != (r != c))
        return false;
      adjust = r != c;
      Inst* dst = singleUse(r);
      if (!dst || dst->bb != B || dst->op != Op::Store || dst->size > 4 || dst->args[0] == r)
        return false;
      extract &= dst->size <= 2;
      results.push(r);
    }

    // Do not move conversions across calls or inline assembly.
    u32 end = 0;
    for (Inst* r : results)
      if (pos[r->id] > end)
        end = pos[r->id];
    for (u32 j = pos[st->id] + 1; j < end; j++) {
      Op op = B->insts[j]->op;
      if (isMemEffect(op))
        return false;
    }
    Loc loc = results[0]->loc;
    auto emit = [&](Op op, u8 ty, Inst* a = nullptr, Inst* b = nullptr) {
      Inst* i = newInst(op, ty, loc, a, b);
      insertBefore(st, i);
      return i;
    };
    if (M.wordBits > 32)
      v = emit(Op::And, IT_VF32, emit(Op::FEq, IT_VF32, v, v), v);
    v = emit(Op::FToI, IT_V32, v);
    v->sign = true;
    if (adjust) {
      Inst* n = emit(Op::Const, IT_W);
      n->imm = 31;
      v = emit(Op::Add, IT_V32, v, emit(Op::ShrA, IT_V32, v, n));
    }
    if (extract) {
      for (u32 k = 0; k < results.n; k++) {
        Inst* e = newInst(Op::VExtract, IT_W, results[k]->loc, v);
        e->size = 2;
        e->imm = 2 * k + M.bigEndian;
        insertBefore(loads[k], e);
        Inst* dst = singleUse(results[k]);
        removeUser(results[k], dst);
        dst->args[1] = e;
        e->users.push(dst);
      }
      killInst(st);
      return true;
    }
    removeUser(st->args[1], st);
    st->args[1] = v;
    v->users.push(st);
    st->tc = TC_ANY;
    for (u32 k = 0; k < loads.n; k++) {
      Inst* l = newInst(Op::Load, IT_W, results[k]->loc, loads[k]->args[0]);
      l->size = 4;
      l->sign = true;
      insertBefore(loads[k], l);
      replaceAllUses(results[k], l);
    }
    return true;
  }

  bool convertSlots() {
    if (!f->slots.n || !(M.vec.caps[IT_VF32 - IT_V8] & VC_FTOI))
      return false;
    Vec<u32> refs;
    refs.assign(f->slots.n, 0);
    Vec<Inst*> stores;
    for (Block* b : f->blocks)
      for (Inst* i : b->insts) {
        if (i->op == Op::Slot)
          refs[i->imm]++;
        if (i->op == Op::VStore && i->args[0]->op == Op::Slot && i->args[1]->ty == IT_VF32)
          stores.push(i);
      }
    bool any = false;
    for (Inst* st : stores)
      if (refs[st->args[0]->imm] == 1) {
        B = st->bb;
        reindex();
        any |= convertSlot(st);
      }
    return any;
  }

  // A shared load can disappear if its scalar uses need the lane only
  // on a conditional path. Extract at their common dominator.
  Block* extractBlock(Inst* x, Inst* store, u32 lastPos) {
    Block* at = nullptr;
    for (Inst* u : x->users) {
      if (u->op == Op::DbgValue || (u == store && u->args[0] != x))
        continue;
      if (u->bb == B || u->op == Op::Phi || f->domOrder[u->bb->id] < 0)
        return nullptr;
      if (!at)
        at = u->bb;
      Block* p = u->bb;
      while (p != at) {
        Block*& lower = f->domOrder[p->id] > f->domOrder[at->id] ? p : at;
        lower = f->blocks[f->domIdom[lower->id]];
      }
    }
    if (!at || at == B)
      return nullptr;
    // Do not cross a call/syscall/asm between the vector def and the extract.
    for (u32 k = lastPos + 1; k < B->insts.n; k++) {
      Inst* m = B->insts[k];
      if (!m->dead && (isCall(m->op) || m->op == Op::Syscall || m->op == Op::Asm))
        return nullptr;
    }
    // Do not sink the extract into a nested loop or across calls in intermediate blocks.
    for (Block* p = at; p != B; p = p->preds[0]) {
      if (p->preds.n != 1)
        return nullptr;
      if (p != at)
        for (Inst* m : p->insts)
          if (!m->dead && (isCall(m->op) || m->op == Op::Syscall || m->op == Op::Asm))
            return nullptr;
    }
    return at;
  }

  // the most vector values of B live at once up to position hi (after
  // reindex): from a definition to its last user in B, or to B's end for a
  // user elsewhere
  RIVR_NOINLINE u32 liveVecs(u32 hi) {
    Vec<i32>& d = liveTo;
    if (!d.n) {
      d.assign(B->insts.n + 1, 0);
      for (u32 k = 0; k < B->insts.n; k++) {
        Inst* x = B->insts[k];
        if (x->dead || !isVecTy(x->ty))
          continue;
        u32 end = k;
        for (Inst* u : x->users)
          if (!u->dead && u->op != Op::DbgValue)
            end = u->bb != B || u->op == Op::Phi ? B->insts.n : pos[u->id] > end ? pos[u->id]
                                                                                 : end;
        d[k]++;
        d[end]--;
      }
      i32 live = 0, most = 0;
      for (i32& x : d) {
        live += x;
        x = most = live > most ? live : most;
      }
    }
    return (u32)d[hi];
  }

  // a store and its place, ordered by object, index, offset and position
  struct Place {
    Inst* st;
    Addr a;
    u32 k;
  };
  static i32 cmpPlace(const Place& x, const Place& y) {
    auto cmp = [](auto a, auto b) { return a < b ? -1 : a > b; };
    auto key = [](const Inst* b) { return !isObject((Inst*)b) ? (u64)b->id << 2 : (u64)b->imm << 2 | (b->op == Op::Slot ? 1 : 2); };
    i32 c = cmp(key(x.a.base), key(y.a.base));
    c = c ? c : cmp(x.a.idx ? x.a.idx->id + 1 : 0, y.a.idx ? y.a.idx->id + 1 : 0);
    c = c ? c : cmp(x.a.sh, y.a.sh);
    c = c ? c : cmp(x.a.off, y.a.off);
    return c ? c : cmp(x.k, y.k);
  }
  RIVR_NOINLINE static void sortPlaces(const Vec<Inst*>& stores, Vec<Place>& ps) {
    ps.clear();
    for (u32 k = 0; k < stores.n; k++)
      if (!stores[k]->dead)
        ps.push(Place{stores[k], decomposeScaledAddr(stores[k]->args[0]), k});
    msort(ps, [](const Place& x, const Place& y) { return cmpPlace(x, y) < 0; });
  }
  // the first store d bytes behind a
  RIVR_NOINLINE static Inst* storeAt(const Vec<Place>& ps, const Addr& a, i64 d) {
    Place p{nullptr, a, 0};
    if (__builtin_add_overflow(a.off, d, &p.a.off))
      return nullptr;
    u32 lo = 0, hi = ps.n;
    while (lo < hi) {
      u32 m = (lo + hi) / 2;
      cmpPlace(ps[m], p) < 0 ? lo = m + 1 : hi = m;
    }
    for (p.k = ~0u; lo < ps.n && cmpPlace(ps[lo], p) <= 0; lo++)
      if (!ps[lo].st->dead)
        return ps[lo].st;
    return nullptr;
  }
  void configure(u8 scalarTy, u8 vecTy) {
    curScalarTy = scalarTy;
    curVecTy = vecTy;
    curElemBytes = (u8)laneBytes(vecTy);
    curW = (u8)(BYTES / curElemBytes);
  }
  RIVR_NOINLINE bool runConfig(Block* b, u8 scalarTy, u8 vecTy) {
    configure(scalarTy, vecTy);
    const u32 elemBytes = curElemBytes, w = curW;
    Vec<Inst*> stores;
    for (Inst* a : b->insts)
      if (!a->dead && a->op == Op::Store && !a->vol && !offElem(M, a) && a->size == elemBytes && a->args[1]->ty == scalarTy)
        stores.push(a);
    if (stores.n < w)
      return false;
    B = b;
    bool any = false, sorted = false;
    Vec<Place> ps;
    reindex();
    for (bool progress = true; progress;) {
      progress = false;
      for (Inst* s0 : stores) {
        if (s0->dead)
          continue;
        if (!sorted)
          sortPlaces(stores, ps);
        sorted = true;
        Addr a0 = decomposeScaledAddr(s0->args[0]);
        Inst** grp = group();
        grp[0] = s0;
        for (u32 k = 1; k < w; k++)
          grp[k] = storeAt(ps, a0, k * elemBytes);
        bool full = true;
        for (u32 k = 1; k < w; k++)
          full &= grp[k] != nullptr;
        if (!full || !canGroupStores(grp))
          continue;
        // within the unit's registers (as the loop vectorizer's budget): the
        // values that wait for their stores before this one's (emit puts a value
        // behind its operands, as early as the block's start), it and two operands
        u32 to = 0;
        for (u32 k = 0; k < w; k++)
          to = pos[grp[k]->id] > to ? pos[grp[k]->id] : to;
        if (M.vec.regs && liveVecs(to) + 3 > M.vec.regs)
          continue;
        curSeg = seg[grp[0]->id];
        Inst** vals = operands(grp, 1);
        nodes.clear();
        i32 sc = (i32)w, vc = 1;  // w scalar stores -> 1 vector store
        i32 root = build(vals, 12, sc, vc, to);
        if (root < 0)
          continue;
        Inst* last = grp[0];
        u32 lp = indexOf(last);
        u8 tc = grp[0]->tc;
        for (u32 k = 1; k < w; k++) {
          u32 p = indexOf(grp[k]);
          if (p > lp) {
            lp = p;
            last = grp[k];
          }
          if (grp[k]->tc != tc)
            tc = TC_ANY;
        }
        Vec<Block*> extracts;
        bool extractAll = false;
        if (nodes[root].k == N_LOAD && scalarTy == IT_W && elemBytes * 8u == M.wordBits &&
            (M.vec.caps[vecTy - IT_V8] & VC_EXTRACT) && B->term()->op == Op::CondBr) {
          if (!domReady) {
            ensureDominators(f);
            domReady = true;
          }
          extractAll = true;
          for (u32 k = 0; k < w; k++) {
            extracts.push(extractBlock(vals[k], grp[k], lp));
            extractAll &= extracts.back() != nullptr;
          }
        }
        // Break a tie only if no scalar load survives the copy.
        if (vc > sc || (vc == sc && !extractAll))
          continue;
        Inst* v = emit(root);
        Inst* cw = newInst(Op::Const, IT_W, grp[0]->loc);
        cw->imm = w;
        Inst* vst = newInst(Op::VStore, IT_VOID, grp[0]->loc, grp[0]->args[0], v, cw);
        vst->size = curElemBytes;
        vst->tc = tc;
        insertBefore(last, cw);
        insertBefore(last, vst);
        for (u32 k = 0; k < w; k++) {
          for (Inst* arg : grp[k]->args)
            removeUser(arg, grp[k]);
          grp[k]->args.clear();
          grp[k]->dead = true;
        }
        for (u32 k = 0; k < extracts.n; k++) {
          Block* at = extracts[k];
          if (!at)
            continue;
          Inst* x = vals[k];
          Inst* e = newInst(Op::VExtract, IT_W, x->loc, v);
          e->bb = at;
          e->size = curElemBytes;
          e->imm = k;
          u32 p = 0;
          while (at->insts[p]->op == Op::Phi)
            p++;
          at->insts.insert(p, e);
          for (u32 j = x->users.n; j-- > 0;)
            if (x->users[j]->op == Op::DbgValue && !irDominates(f, at, x->users[j]->bb))
              dropArgs(x->users[j]);
          replaceAllUses(x, e);
          killInst(x);
          sorted = false;  // x may be in an address
        }
        any = progress = true;
        reindex();
      }
    }
    return any;
  }

  RIVR_NOINLINE bool runLoopPhis(Block* b) {
    if (b->preds.n != 2 || !(M.vec.caps[IT_V32 - IT_V8] & VC_ADD))
      return false;
    if (b->id >= f->domOrder.n || f->domOrder[b->id] < 0)
      return false;
    u32 preIdx = 2;
    for (u32 k = 0; k < 2; k++) {
      Block* p = b->preds[k];
      Block* q = b->preds[1 - k];
      if (q->id < f->domOrder.n && f->domOrder[q->id] >= 0 && irDominates(f, b, q) &&
          !(p->id < f->domOrder.n && f->domOrder[p->id] >= 0 && irDominates(f, b, p)))
        preIdx = k;
    }
    if (preIdx > 1)
      return false;
    u32 backIdx = 1 - preIdx;
    Block *pre = b->preds[preIdx], *back = b->preds[backIdx];
    if (back != b) {
      if (back->preds.n != 1 || back->preds[0] != b || !back->term() || back->term()->op != Op::Br)
        return false;
      for (Inst* x : back->insts)
        if (!x->dead && x->op != Op::DbgValue && x != back->term())
          return false;
    }

    Vec<Inst*> phis;
    for (Inst* p : b->insts) {
      if (p->op != Op::Phi)
        break;
      if (p->dead || p->ty != IT_W || p->args.n != 2)
        continue;
      Inst *init = p->args[preIdx], *next = p->args[backIdx];
      if (init->dead || init->op != Op::Load || init->vol || init->size != 4 || init->ty != IT_W || init->bb != pre)
        continue;
      if (next->dead || next->bb != b || next->op == Op::Phi)
        continue;
      bool outUse = false;
      for (Inst* u : p->users)
        if (!u->dead && u->op != Op::DbgValue && u->bb != b)
          outUse = true;
      if (!outUse)
        phis.push(p);
    }
    configure(IT_W, IT_V32);
    const u32 w = curW;
    if (phis.n < w)
      return false;

    struct Grp {
      Inst **phi, **init, **next, **exitStore;
      Block* exitB = nullptr;
      Inst* vphi = nullptr;
    };
    Vec<Grp> grps;
    Vec<Addr> laddrs;
    for (Inst* p : phis)
      laddrs.push(decomposeScaledAddr(p->args[preIdx]->args[0]));
    Vec<u32> order;
    for (u32 i = 0; i < phis.n; i++)
      order.push(i);
    for (u32 i = 1; i < order.n; i++) {
      u32 x = order[i], j = i;
      while (j && laddrs[order[j - 1]].off > laddrs[x].off) {
        order[j] = order[j - 1];
        j--;
      }
      order[j] = x;
    }
    Vec<u8> used;
    used.assign(phis.n, 0);
    Vec<u32> idx;
    B = pre;
    reindex();
    for (u32 oi = 0; oi < order.n; oi++) {
      u32 i = order[oi];
      if (used[i])
        continue;
      const Addr& a0 = laddrs[i];
      idx.assign(w, ~0u);
      idx[0] = i;
      for (u32 oj = oi + 1; oj < order.n; oj++) {
        u32 j = order[oj];
        if (used[j])
          continue;
        const Addr& aj = laddrs[j];
        if (!sameObject(a0.base, aj.base) || aj.idx != a0.idx || aj.sh != a0.sh)
          continue;
        i64 d = aj.off - a0.off;
        if (d > 0 && d < BYTES && d % curElemBytes == 0 && idx[(u32)d / curElemBytes] == ~0u)
          idx[(u32)d / curElemBytes] = j;
      }
      bool full = true;
      for (u32 x : idx)
        full &= x != ~0u;
      if (!full)
        continue;
      Grp g{group(), group(), group(), group()};
      for (u32 k = 0; k < w; k++) {
        g.phi[k] = phis[idx[k]];
        g.init[k] = g.phi[k]->args[preIdx];
        g.next[k] = g.phi[k]->args[backIdx];
      }
      curSeg = seg[g.init[0]->id];
      if (!canGroupLoads(g.init))
        continue;
      bool ok = true;
      Block* eb = nullptr;
      u32 nOut = 0;
      for (u32 k = 0; k < w && ok; k++) {
        Inst* st = nullptr;
        for (Inst* u : g.next[k]->users) {
          if (u->dead || u->op == Op::DbgValue || u->bb == b)
            continue;
          if (st || u->op != Op::Store || u->vol || u->size != 4 || u->args[1] != g.next[k] || u->args[0] == g.next[k]) {
            ok = false;
            break;
          }
          st = u;
        }
        g.exitStore[k] = st;
        if (st) {
          nOut++;
          if (!eb)
            eb = st->bb;
          else if (eb != st->bb)
            ok = false;
        }
      }
      if (!ok || (nOut && nOut != w))
        continue;
      if (eb) {
        B = eb;
        reindex();
        if (!canGroupStores(g.exitStore)) {
          B = pre;
          reindex();
          continue;
        }
        g.exitB = eb;
        B = pre;
        reindex();
      }
      for (u32 k = 0; k < w; k++)
        used[idx[k]] = 1;
      grps.push(g);
    }
    if (!grps.n || (M.vec.regs && grps.n + 4 > M.vec.regs))
      return false;

    B = b;
    reindex();
    curSeg = 0;
    for (const Grp& g : grps)
      for (u32 k = 0; k < w; k++)
        if (seg[g.next[k]->id] != 0)
          return false;

    bundleMap.clear();
    for (const Grp& g : grps)
      bundleMap.push(Bundle{g.phi, curVecTy, g.phi[0]});
    nodes.clear();
    i32 sc = 0, vc = 0;
    Vec<i32> roots;
    bool aborted = false;
    for (const Grp& g : grps) {
      sc += (i32)w;
      vc += 1;
      if (g.exitB) {
        sc += (i32)w;
        vc += 1;
      }
      i32 root = build(g.next, 24, sc, vc, B->insts.n);
      if (root < 0) {
        aborted = true;
        break;
      }
      roots.push(root);
    }
    bool keep = !aborted && vc < sc;
    for (const Node& n : nodes)
      if (n.k == N_PACK)
        for (u32 k = 0; k < curW; k++)
          keep &= n.v[k]->bb != b;
    if (!keep) {
      bundleMap.clear();  // their vectors are the scalar phis: no bundles for runConfig
      return false;
    }

    // Emit initial vector loads (or forward from preceding matching VStore) in pre.
    Vec<Inst*> vinits;
    B = pre;
    reindex();
    for (const Grp& g : grps) {
      Inst* first = g.init[0];
      u32 fp = pos[first->id];
      u8 tc = g.init[0]->tc;
      for (u32 k = 1; k < w; k++) {
        if (pos[g.init[k]->id] < fp) {
          fp = pos[g.init[k]->id];
          first = g.init[k];
        }
        if (g.init[k]->tc != tc)
          tc = TC_ANY;
      }
      Addr a0 = decomposeScaledAddr(g.init[0]->args[0]);
      Inst* fwd = nullptr;
      for (u32 k = fp; k-- > 0;) {
        Inst* m = pre->insts[k];
        if (m->dead || m->op == Op::DbgValue)
          continue;
        if (isMemBarrier(m->op) || m->op == Op::SlotEnd || m->vol)
          break;
        if (m->op == Op::VStore && !m->imm && (m->aux == 0 || m->aux == 2) && m->args.n == 3 &&
            m->size == 4 && m->args[1]->ty == IT_V32 && isC(m->args.back()) &&
            m->args.back()->imm == w && adjacentAt(a0, decomposeScaledAddr(m->args[0]), 0)) {
          fwd = m->args[1];
          break;
        }
        if ((m->op == Op::Store || m->op == Op::VStore) &&
            mayAlias(m->args[0], irAccessBytes(m), m->tc, g.init[0]->args[0], BYTES, tc))
          break;
      }
      if (fwd) {
        vinits.push(fwd);
      } else {
        Loc loc = g.init[0]->loc;
        Inst* cw = newInst(Op::Const, IT_W, loc);
        cw->imm = w;
        Inst* vl = newInst(Op::VLoad, IT_V32, loc, g.init[0]->args[0], cw);
        vl->size = 4;
        vl->tc = tc;
        insertBefore(first, cw);
        insertBefore(first, vl);
        vinits.push(vl);
      }
    }

    // Create vector Phis in b and emit the vectorized loop body.
    B = b;
    for (Grp& g : grps) {
      g.vphi = newInst(Op::Phi, IT_V32, g.phi[0]->loc);
      b->insts.insert(0, g.vphi);
    }
    for (Node& n : nodes)
      if (n.reused)
        for (const Grp& g : grps)
          if (n.reused == g.phi[0])
            n.reused = g.vphi;
    for (Bundle& bd : bundleMap)
      for (const Grp& g : grps)
        if (bd.vec == g.phi[0])
          bd.vec = g.vphi;
    reindex();
    curSeg = 0;
    curPre = pre;
    permCache.clear();
    Vec<Inst*> vnexts;
    for (u32 gi = 0; gi < grps.n; gi++)
      vnexts.push(emit(roots[gi]));
    curPre = nullptr;
    for (u32 gi = 0; gi < grps.n; gi++) {
      if (preIdx == 0) {
        addArg(grps[gi].vphi, vinits[gi]);
        addArg(grps[gi].vphi, vnexts[gi]);
      } else {
        addArg(grps[gi].vphi, vnexts[gi]);
        addArg(grps[gi].vphi, vinits[gi]);
      }
    }

    // Emit vector exit stores and forward to matching VLoads in exitB.
    for (u32 gi = 0; gi < grps.n; gi++) {
      Grp& g = grps[gi];
      if (!g.exitB)
        continue;
      B = g.exitB;
      Inst* last = g.exitStore[0];
      u32 lp = indexOf(last);
      u8 tc = g.exitStore[0]->tc;
      for (u32 k = 1; k < w; k++) {
        u32 p = indexOf(g.exitStore[k]);
        if (p > lp) {
          lp = p;
          last = g.exitStore[k];
        }
        if (g.exitStore[k]->tc != tc)
          tc = TC_ANY;
      }
      Loc loc = g.exitStore[0]->loc;
      Inst* cw = newInst(Op::Const, IT_W, loc);
      cw->imm = w;
      Inst* vst = newInst(Op::VStore, IT_VOID, loc, g.exitStore[0]->args[0], vnexts[gi], cw);
      vst->size = 4;
      vst->tc = tc;
      insertBefore(last, cw);
      insertBefore(last, vst);
      for (u32 k = 0; k < w; k++) {
        for (Inst* arg : g.exitStore[k]->args)
          removeUser(arg, g.exitStore[k]);
        g.exitStore[k]->args.clear();
        g.exitStore[k]->dead = true;
      }
      Addr a0 = decomposeScaledAddr(vst->args[0]);
      for (u32 p = indexOf(vst) + 1; p < B->insts.n; p++) {
        Inst* m = B->insts[p];
        if (m->dead || m->op == Op::DbgValue)
          continue;
        if (isMemBarrier(m->op) || m->op == Op::SlotEnd || m->vol)
          break;
        if (m->op == Op::VLoad && !m->imm && (m->aux == 0 || m->aux == 2) && m->args.n == 2 &&
            m->size == 4 && m->ty == IT_V32 && isC(m->args.back()) &&
            m->args.back()->imm == w && adjacentAt(a0, decomposeScaledAddr(m->args[0]), 0)) {
          replaceAllUses(m, vnexts[gi]);
          killInst(m);
          continue;
        }
        if ((m->op == Op::Store || m->op == Op::VStore) &&
            mayAlias(m->args[0], irAccessBytes(m), m->tc, vst->args[0], BYTES, tc))
          break;
      }
    }
    return true;
  }

  bool runBlock(Block* b) {
    if (M.vec.bytes && M.vec.bytes < BYTES)
      return false;
    ensureLoops();
    curLoopHdr = b->id < loopHdr.n ? loopHdr[b->id] : nullptr;
    if (curLoopHdr && (curLoopHdr != inHdr || f->cfgEpoch != inEpoch)) {
      inHdr = curLoopHdr;
      inEpoch = f->cfgEpoch;
      if (!collectHeaderLoop(f, curLoopHdr, curLoopIn))
        curLoopIn.assign(f->blocks.n, 0);
    }
    bundleMap.clear();
    permCache.clear();
    nodes.clear();
    mem.reset();
    bool any = false;
    if ((M.vec.caps[IT_VF64 - IT_V8] & (VC_FADD | VC_FMUL)) == (VC_FADD | VC_FMUL))
      any |= runConfig(b, IT_F64, IT_VF64);
    if ((M.vec.caps[IT_VF32 - IT_V8] & (VC_FADD | VC_FMUL)) == (VC_FADD | VC_FMUL))
      any |= runConfig(b, IT_F32, IT_VF32);
    if (M.vec.caps[IT_V32 - IT_V8] & VC_ADD) {
      any |= runLoopPhis(b);
      any |= runConfig(b, IT_W, IT_V32);
    }
    if (M.wordBits == 64 && (M.vec.caps[IT_V64 - IT_V8] & VC_ADD))
      any |= runConfig(b, IT_W, IT_V64);
    return any;
  }
};

}  // namespace

bool slpVectorize(IRModule& m, IRFunc* f) {
  if (!(m.features & FT_VEC))
    return false;
  SLP slp(m, f);
  bool any = slp.convertSlots();
  if (!m.vec.slp)
    return any;
  for (Block* b : f->blocks)
    any |= slp.runBlock(b);
  return any;
}
