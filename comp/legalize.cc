// rivr - splits 64-bit integers into word pairs for 32-bit targets
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Every IT_I64 value becomes a lo/hi pair of IT_W words. Operations without
// a short word sequence (division, conversions to and from floats) call the
// runtime helpers of the builtin prelude. Calls keep the original argument
// types in argTy so the target can assign register pairs per its ABI.
#include "ir.h"

namespace {

struct Pair { Inst* lo = nullptr; Inst* hi = nullptr; };

struct Legalizer {
  IRModule& M;
  IRFunc* f;
  Vec<Pair> parts;     // by instruction id
  Vec<Inst*> out;      // rebuilt instruction list of the current block
  Block* cur = nullptr;
  Loc loc;             // of the instruction being expanded

  Legalizer(IRModule& m, IRFunc* fn) : M(m), f(fn) {}

  Inst* mk(Op op, u8 ty, Inst* a = nullptr, Inst* b = nullptr) {
    Inst* i = M.A.make<Inst>();
    i->op = op;
    i->ty = ty;
    i->id = f->nextId++;
    i->bb = cur;
    i->loc = loc;
    if (a) addArg(i, a);
    if (b) addArg(i, b);
    out.push(i);
    return i;
  }
  Inst* k(i64 v) { Inst* c = mk(Op::Const, IT_W); c->imm = (i32)(u32)v; return c; }
  Inst* w(Op op, Inst* a, Inst* b = nullptr) { return mk(op, IT_W, a, b); }

  void setPair(Inst* old, Inst* lo, Inst* hi) {
    if (parts.n <= old->id) parts.resize(old->id + 1);
    parts[old->id] = Pair{lo, hi};
  }
  Pair P(Inst* v) {
    if (v->op == Op::Const && v->ty == IT_I64) return Pair{k(v->imm), k(v->imm >> 32)};
    if (v->id >= parts.n || !parts[v->id].lo) fatal("internal: 64-bit value used before its definition");
    return parts[v->id];
  }
  // shift amount as a word, taken modulo 64
  Inst* amount(Inst* v) {
    Inst* a = v->ty == IT_I64 ? P(v).lo : v;
    return w(Op::And, a, k(63));
  }

  u32 helper(const char* name) {
    for (u32 n = 0; n < M.funcs.n; n++)
      if (S(M.funcs[n]->name) == std::string(name)) return n;
    fatal("internal: runtime helper '%s' missing", name);
  }

  // call with 64-bit arguments split, result split into Call and CallRes
  Inst* call(u32 fn, Inst* const* args, u32 n, u8 ty, Inst* old, Inst* templ) {
    Vec<Inst*> words;
    for (u32 j = 0; j < n; j++) {
      if (args[j]->ty == IT_I64) { Pair p = P(args[j]); words.push(p.lo); words.push(p.hi); }
      else words.push(args[j]);
    }
    Inst* c = mk(templ ? templ->op : Op::Call, ty == IT_I64 ? (u8)IT_W : ty);
    c->imm = fn;
    for (u32 j = 0; j < n; j++) c->argTy.push(args[j]->ty);
    for (Inst* a : words) addArg(c, a);
    // the pair result is marked, CallRes may become dead
    if (ty == IT_I64) {
      c->aux = 1;
      Inst* hi = w(Op::CallRes, c);
      hi->imm = 1;
      setPair(old, c, hi);
    }
    return c;
  }
  Inst* callHelper(const char* name, Inst* old, u8 ty) {
    return call(helper(name), old->args.p, old->args.n, ty, old, nullptr);
  }

  // the count is a word, lowering truncates it
  void rotate(Inst* i) {
    Pair x = P(i->args[0]);
    Inst* amt = i->args[1];
    bool right = i->op == Op::RotR;
    if (amt->op == Op::Const) {
      u32 s = (u32)amt->imm & 63;
      if (right) s = (64 - s) & 63;
      Inst* lo = x.lo, *hi = x.hi;
      if (s >= 32) { std::swap(lo, hi); s -= 32; }
      if (!s) { setPair(i, lo, hi); return; }
      setPair(i, w(Op::Or, w(Op::Shl, lo, k(s)), w(Op::ShrL, hi, k(32 - s))),
              w(Op::Or, w(Op::Shl, hi, k(s)), w(Op::ShrL, lo, k(32 - s))));
      return;
    }
    // branchless: swap the words when s >= 32, then a funnel shift by s mod 32
    Inst* s = w(Op::And, amt, k(63));
    if (right) s = w(Op::And, w(Op::Neg, s), k(63));
    Inst* m = w(Op::Neg, w(Op::And, w(Op::ShrL, s, k(5)), k(1)));
    Inst* nm = w(Op::Not, m);
    Inst* lo = w(Op::Or, w(Op::And, x.lo, nm), w(Op::And, x.hi, m));
    Inst* hi = w(Op::Or, w(Op::And, x.hi, nm), w(Op::And, x.lo, m));
    Inst* t = w(Op::And, s, k(31));
    Inst* inv = w(Op::Xor, t, k(31));  // 31 - t, x >> (32 - t) is (x >> 1) >> (31 - t)
    setPair(i, w(Op::Or, w(Op::Shl, lo, t), w(Op::ShrL, w(Op::ShrL, hi, k(1)), inv)),
            w(Op::Or, w(Op::Shl, hi, t), w(Op::ShrL, w(Op::ShrL, lo, k(1)), inv)));
  }

  void shift(Inst* i) {
    Pair a = P(i->args[0]);
    Inst* amt = i->args[1];
    Op op = i->op;
    if (amt->op == Op::Const) {
      u32 s = (u32)amt->imm & 63;
      Inst* lo, *hi;
      if (!s) { lo = a.lo; hi = a.hi; }
      else if (op == Op::Shl) {
        if (s < 32) { hi = w(Op::Or, w(Op::Shl, a.hi, k(s)), w(Op::ShrL, a.lo, k(32 - s))); lo = w(Op::Shl, a.lo, k(s)); }
        else { hi = w(Op::Shl, a.lo, k(s - 32)); lo = k(0); }
      } else {
        bool ar = op == Op::ShrA;
        if (s < 32) {
          lo = w(Op::Or, w(Op::ShrL, a.lo, k(s)), w(Op::Shl, a.hi, k(32 - s)));
          hi = w(ar ? Op::ShrA : Op::ShrL, a.hi, k(s));
        } else {
          lo = w(ar ? Op::ShrA : Op::ShrL, a.hi, k(s - 32));
          hi = ar ? w(Op::ShrA, a.hi, k(31)) : k(0);
        }
      }
      setPair(i, lo, hi);
      return;
    }
    // branchless: t = s mod 32, m all ones when s >= 32; shifts stay below 32
    Inst* s = amount(amt);
    Inst* t = w(Op::And, s, k(31));
    Inst* m = w(Op::Neg, w(Op::And, w(Op::ShrL, s, k(5)), k(1)));
    Inst* nm = w(Op::Not, m);
    Inst* inv = w(Op::Xor, t, k(31));  // 31 - t
    if (op == Op::Shl) {
      Inst* los = w(Op::Shl, a.lo, t);
      Inst* his = w(Op::Or, w(Op::Shl, a.hi, t), w(Op::ShrL, w(Op::ShrL, a.lo, k(1)), inv));
      setPair(i, w(Op::And, los, nm), w(Op::Or, w(Op::And, his, nm), w(Op::And, los, m)));
      return;
    }
    bool ar = op == Op::ShrA;
    Inst* his = w(ar ? Op::ShrA : Op::ShrL, a.hi, t);
    Inst* los = w(Op::Or, w(Op::ShrL, a.lo, t), w(Op::Shl, w(Op::Shl, a.hi, k(1)), inv));
    Inst* lo = w(Op::Or, w(Op::And, los, nm), w(Op::And, his, m));
    Inst* fill = ar ? w(Op::And, w(Op::ShrA, a.hi, k(31)), m) : k(0);
    setPair(i, lo, w(Op::Or, w(Op::And, his, nm), fill));
  }

  Inst* compare(Inst* i) {
    Pair a = P(i->args[0]), b = P(i->args[1]);
    switch (i->op) {
    case Op::Eq: case Op::Ne:
      return w(i->op, w(Op::Or, w(Op::Xor, a.lo, b.lo), w(Op::Xor, a.hi, b.hi)), k(0));
    default: {
      Op hiLt = i->op == Op::LtS || i->op == Op::LeS ? Op::LtS : Op::LtU;
      Op loOp = i->op == Op::LtS || i->op == Op::LtU ? Op::LtU : Op::LeU;
      Inst* lt = w(hiLt, a.hi, b.hi);
      Inst* eq = w(Op::Eq, a.hi, b.hi);
      return w(Op::Or, lt, w(Op::And, eq, w(loOp, a.lo, b.lo)));
    }
    }
  }

  // byte order decides which word holds the high half
  void load(Inst* i) {
    Inst* a = i->args[0];
    Inst* a4 = w(Op::Add, a, k(4));
    Inst* first = w(Op::Load, a), *second = w(Op::Load, a4);
    first->size = second->size = 4;
    first->vol = second->vol = i->vol;
    if (M.bigEndian) setPair(i, second, first);
    else setPair(i, first, second);
  }
  void store(Inst* i) {
    Inst* a = i->args[0];
    Pair v = P(i->args[1]);
    Inst* a4 = w(Op::Add, a, k(4));
    Inst* s1 = mk(Op::Store, IT_VOID, a, M.bigEndian ? v.hi : v.lo);
    Inst* s2 = mk(Op::Store, IT_VOID, a4, M.bigEndian ? v.lo : v.hi);
    s1->size = s2->size = 4;
    s1->vol = s2->vol = i->vol;
  }

  // a double loaded only for its bits is loaded as words, without a float
  // register (the 68881 converts on loading, signaling NaNs become quiet)
  static bool wordsLoad(Inst* i) {
    if (i->op != Op::Load || i->ty != IT_F64 || i->vol) return false;
    u32 n = 0;
    for (Inst* u : i->users) {
      if (u->op == Op::DbgValue) continue;
      if (u->op != Op::Bitcast || u->ty != IT_I64) return false;
      n++;
    }
    return n;
  }
  // a double whose words are known (its loaded words, or the pair it is
  // made of): its bits as an i64 are those, without the round trip
  bool wordsOf(Inst* i) { return i->ty == IT_F64 && i->id < parts.n && parts[i->id].lo; }
  bool usesI64(Inst* i) {
    if (i->ty == IT_I64) return true;
    for (Inst* a : i->args) if (a->ty == IT_I64) return true;
    return i->op == Op::FToI && !i->sign;  // unsigned word conversion is a helper too
  }

  // returns the replacement for a word or float result, or null
  Inst* expand(Inst* i) {
    Inst* a = i->args.n ? i->args[0] : nullptr;
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    switch (i->op) {
    case Op::Const: setPair(i, k(i->imm), k(i->imm >> 32)); return nullptr;
    case Op::Arg: {
      Inst* lo = mk(Op::Arg, IT_W), *hi = mk(Op::Arg, IT_W);
      lo->imm = hi->imm = i->imm;
      lo->aux = 1;
      hi->aux = 2;
      setPair(i, lo, hi);
      return nullptr;
    }
    case Op::Add: case Op::Sub: {
      Pair x = P(a), y = P(b);
      Inst* lo = w(i->op, x.lo, y.lo);
      Inst* carry = i->op == Op::Add ? w(Op::LtU, lo, x.lo) : w(Op::LtU, x.lo, y.lo);
      setPair(i, lo, w(i->op, w(i->op, x.hi, y.hi), carry));
      return nullptr;
    }
    case Op::Mul: {
      // without multiplication there is no MulHU either
      if (!(M.features & FT_MUL)) { callHelper("__muldi3", i, IT_I64); return nullptr; }
      Pair x = P(a), y = P(b);
      Inst* cross = w(Op::Add, w(Op::Mul, x.lo, y.hi), w(Op::Mul, x.hi, y.lo));
      setPair(i, w(Op::Mul, x.lo, y.lo), w(Op::Add, w(Op::MulHU, x.lo, y.lo), cross));
      return nullptr;
    }
    // a select of 64-bit values selects each half on the word condition
    case Op::Select: {
      Pair x = P(b), y = P(i->args[2]);
      Inst* lo = w(Op::Select, a, x.lo), *hi = w(Op::Select, a, x.hi);
      addArg(lo, y.lo);
      addArg(hi, y.hi);
      setPair(i, lo, hi);
      return nullptr;
    }
    case Op::And: case Op::Or: case Op::Xor: {
      Pair x = P(a), y = P(b);
      setPair(i, w(i->op, x.lo, y.lo), w(i->op, x.hi, y.hi));
      return nullptr;
    }
    case Op::Not: { Pair x = P(a); setPair(i, w(Op::Not, x.lo), w(Op::Not, x.hi)); return nullptr; }
    case Op::Neg: {
      Pair x = P(a);
      setPair(i, w(Op::Neg, x.lo), w(Op::Sub, w(Op::Neg, x.hi), w(Op::Ne, x.lo, k(0))));
      return nullptr;
    }
    case Op::Shl: case Op::ShrL: case Op::ShrA:
      // a word shift by a 64-bit amount only needs its low word
      if (i->ty != IT_I64) return w(i->op, a, P(b).lo);
      shift(i);
      return nullptr;
    case Op::RotL: case Op::RotR: rotate(i); return nullptr;
    // the high word's, plus the low word's when the high word is 0
    case Op::Clz: {
      Pair x = P(a);
      Inst* h = w(Op::Clz, x.hi), *l = w(Op::Clz, x.lo);
      h->imm = l->imm = 32;
      setPair(i, w(Op::Add, h, w(Op::And, w(Op::Neg, w(Op::Eq, x.hi, k(0))), l)), k(0));
      return nullptr;
    }
    case Op::DivS: callHelper("__divdi3", i, IT_I64); return nullptr;
    case Op::DivU: callHelper("__udivdi3", i, IT_I64); return nullptr;
    case Op::RemS: callHelper("__moddi3", i, IT_I64); return nullptr;
    case Op::RemU: callHelper("__umoddi3", i, IT_I64); return nullptr;
    case Op::Eq: case Op::Ne: case Op::LtS: case Op::LeS: case Op::LtU: case Op::LeU: return compare(i);
    case Op::Ext64: setPair(i, a, i->sign ? w(Op::ShrA, a, k(31)) : k(0)); return nullptr;
    case Op::Trunc64: return P(a).lo;
    case Op::DbgValue: {
      Pair p = P(a);
      Inst* d = mk(Op::DbgValue, IT_VOID, p.lo, p.hi);
      d->imm = i->imm;
      return nullptr;
    }
    case Op::Load: load(i); return nullptr;
    case Op::Store: store(i); return nullptr;
    case Op::Call: case Op::CallInd: {
      Inst* c = call((u32)i->imm, i->args.p, i->args.n, i->ty, i, i);
      return i->ty == IT_I64 ? nullptr : c;
    }
    case Op::Ret: {
      Pair x = P(a);
      mk(Op::Ret, IT_VOID, x.lo, x.hi);
      return nullptr;
    }
    // f64 bits and a word pair through a stack slot, in memory order
    case Op::Bitcast: {
      if (i->ty == IT_I64 && wordsOf(a)) { Pair x = P(a); setPair(i, x.lo, x.hi); return nullptr; }
      Inst* s = mk(Op::Slot, IT_W);
      s->imm = f->slots.n;
      f->slots.push(Slot{8, 8});
      Inst* s4 = w(Op::Add, s, k(4));
      if (i->ty == IT_I64) {
        Inst* st = mk(Op::Store, IT_VOID, s, a);
        st->size = 8;
        Inst* first = w(Op::Load, s), *second = w(Op::Load, s4);
        first->size = second->size = 4;
        if (M.bigEndian) setPair(i, second, first);
        else setPair(i, first, second);
        return nullptr;
      }
      Pair x = P(a);
      Inst* s1 = mk(Op::Store, IT_VOID, s, M.bigEndian ? x.hi : x.lo);
      Inst* s2 = mk(Op::Store, IT_VOID, s4, M.bigEndian ? x.lo : x.hi);
      s1->size = s2->size = 4;
      Inst* l = mk(Op::Load, i->ty, s);
      l->size = 8;
      setPair(l, x.lo, x.hi);
      return l;
    }
    case Op::IToF: {
      bool f32 = i->ty == IT_F32;
      return callHelper(i->sign ? (f32 ? "__floatdisf" : "__floatdidf") : (f32 ? "__floatundisf" : "__floatundidf"), i, i->ty);
    }
    case Op::FToI: {
      bool f32 = a->ty == IT_F32;
      if (i->ty != IT_I64) return callHelper(f32 ? "__fixunssfsi" : "__fixunsdfsi", i, IT_W);
      callHelper(i->sign ? (f32 ? "__fixsfdi" : "__fixdfdi") : (f32 ? "__fixunssfdi" : "__fixunsdfdi"), i, IT_I64);
      return nullptr;
    }
    default: fatal("internal: cannot legalize 64-bit '%s'", opName(i->op));
    }
  }

  void run() {
    // phis first, their operands may be defined later in loops
    Vec<Inst*> phis;
    for (Block* b : f->blocks)
      for (Inst* i : b->insts)
        if (i->op == Op::Phi && i->ty == IT_I64) {
          Inst* lo = M.A.make<Inst>(), *hi = M.A.make<Inst>();
          for (Inst* p : {lo, hi}) { p->op = Op::Phi; p->ty = IT_W; p->id = f->nextId++; p->bb = b; p->loc = i->loc; }
          setPair(i, lo, hi);
          phis.push(i);
        }
    // and the words of doubles loaded for their bits, in their place
    for (Block* b : f->blocks) {
      cur = b;
      for (u32 k = 0; k < b->insts.n; k++) {
        Inst* i = b->insts[k];
        if (!wordsLoad(i)) continue;
        out.clear();
        loc = i->loc;
        load(i);
        for (u32 j = 0; j < out.n; j++) b->insts.insert(k + 1 + j, out[j]);
        k += out.n;
      }
    }
    Vec<Inst*> dead;
    for (Block* b : f->blocks) {
      cur = b;
      out.clear();
      for (Inst* i : b->insts) {
        if (i->op == Op::Load && wordsOf(i)) { dead.push(i); continue; }
        if (i->op == Op::Phi && i->ty == IT_I64) {
          out.push(parts[i->id].lo);
          out.push(parts[i->id].hi);
          dead.push(i);
          continue;
        }
        // the debug value of a double loaded as words: those words
        bool words = i->op == Op::DbgValue && i->args.n == 1 && i->args[0]->op == Op::Load && wordsOf(i->args[0]);
        if (!usesI64(i) && !words) { out.push(i); continue; }
        loc = i->loc;
        Inst* r = expand(i);
        if (r) replaceAllUses(i, r);
        dead.push(i);
      }
      b->insts.clear();
      for (Inst* i : out) b->insts.push(i);
    }
    // constant phi operands get their words in the entry block
    for (Inst* p : phis)
      for (Inst* a : p->args) {
        Pair x;
        if (a->op == Op::Const) {
          cur = f->blocks[0];
          out.clear();
          x = Pair{k(a->imm), k(a->imm >> 32)};
          cur->insts.insert(0, x.lo);
          cur->insts.insert(0, x.hi);
        } else {
          x = P(a);
        }
        addArg(parts[p->id].lo, x.lo);
        addArg(parts[p->id].hi, x.hi);
      }
    for (Inst* i : dead) {
      for (Inst* a : i->args) removeUser(a, i);
      i->args.clear();
      i->dead = true; irEpoch++;
    }
  }
};

} // namespace

void legalize(IRModule& m, IRFunc* f) {
  Legalizer L(m, f);
  L.run();
  irCleanup(f);
}
