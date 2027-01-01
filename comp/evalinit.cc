// rivr - constant initialization: static initializers run at compile time
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// ISO C++ [basic.start.static]: an object whose initializer is a constant
// expression has its value before any dynamic initialization, also that of
// other files. Each initializer is interpreted on the IR as lowered, with
// memory as separate objects and addresses as object and offset. What it
// cannot know (other files' functions, objects that may change, the order of
// unrelated addresses) ends the attempt, and the initializer runs at startup.
#include "evalinit.h"
#include "fold.h"
#include "real.h"

namespace {

constexpr u32 STEPS = 1 << 21;                      // instructions and words of memory for one initializer
constexpr u32 DEPTH = 512;                          // nested calls ([implimits])
constexpr std::string_view DIV21 = "__rv_tidiv21";  // of comp/wide.cc, inline assembly on x86-64

bool isAlloc(std::string_view n) {
  return n == "_Znwm" || n == "_Znwj" || n == "_Znam" || n == "_Znaj" || n == "malloc" || n == "alloc";
}
bool isFree(std::string_view n) { return svSub(n, 0, 6) == "_ZdlPv" || svSub(n, 0, 6) == "_ZdaPv" || n == "free"; }

// a word or float's bits; with obj an address: object obj - 1, at offset v
struct Val {
  i64 v = 0;
  u32 obj = 0;
  u64 high = 0;  // of a long double (Real::decode)
};
struct Ptr {
  u64 off;
  Val to;
};
struct Obj {
  static constexpr bool relocatable = true;
  enum Kind : u8 { LOCAL,
                   HEAP,
                   GLOBAL,
                   FUNC } kind = LOCAL;
  bool live = true, writable = true;
  u32 idx = 0;  // of the global or function
  u64 size = 0;
  Vec<u8> data;
  // addresses stored in it: no two overlap, so at most one starts in each word
  Vec<Ptr> ptrs;
  Vec<u32> inWord;  // by word: the one that starts in it, index + 1
};

struct Eval {
  IRModule& M;
  const Vec<u8>& known;  // by global: constant from here on
  const u32 self;        // the global being initialized
  const bool flip;       // the order of unrelated objects' addresses
  bool ordered = false;  // it was asked for
  u32 depth = 0;
  u64 steps = 0, limit = STEPS;
  ConstSource* src = nullptr;
  const u32 word;
  Vec<Obj> objs;
  IdVec<u32> ofGlobal, ofFunc;  // object + 1

  Eval(IRModule& m, const Vec<u8>& k, u32 g, bool fl) : M(m), known(k), self(g), flip(fl), word(m.ptrBits / 8) {
    ofGlobal.resize(m.globals.n);
    ofFunc.resize(m.funcs.n);
  }

  u32 add(Obj::Kind kind, u32 idx, u64 size) {
    steps += size / 8;
    Obj o;
    o.kind = kind;
    o.idx = idx;
    o.size = size;
    if (kind != Obj::FUNC && steps <= limit)
      o.data.resize((u32)size);
    objs.push(std::move(o));
    return objs.n;
  }
  // of literals only the data is set
  static u64 sizeOf(const Global& g) { return g.size > g.data.n ? g.size : g.data.n; }
  u32 global(u32 g) {
    if (src && M.globals[g].undef)
      src->global(g);
    if (g >= ofGlobal.n)
      ofGlobal.resize(M.globals.n);
    if (ofGlobal[g])
      return ofGlobal[g];
    const Global& G = M.globals[g];
    const bool ro = (G.sect == Global::RODATA || G.sect == Global::RELRO) && !G.undef;
    const bool use = !G.tls && (g == self || ro || (g < known.n && known[g]));
    const u32 k = ofGlobal[g] = add(Obj::GLOBAL, g, use ? sizeOf(G) : 0);
    objs[k - 1].writable = g == self;
    objs[k - 1].live = use;
    if (!use || steps > limit)
      return k;
    for (u32 i = 0; i < G.data.n; i++)
      objs[k - 1].data[i] = G.data[i];
    for (u32 i = 0; i < M.globals[g].refs.n; i++) {  // (a source may add globals)
      const GlobalRef r = M.globals[g].refs[i];
      const u32 to = r.func ? func(r.index) : global(r.index);
      putPtr(objs[k - 1], Ptr{r.off, Val{r.addend, to}});
    }
    return k;
  }
  u32 func(u32 f) {
    if (f >= ofFunc.n)
      ofFunc.resize(f + 1);
    if (!ofFunc[f])
      ofFunc[f] = add(Obj::FUNC, f, 0);
    return ofFunc[f];
  }

  Obj* at(const Val& a, u64 n, bool write) {
    if (!a.obj || steps > limit)
      return nullptr;
    Obj& o = objs[a.obj - 1];
    if (!o.live || o.kind == Obj::FUNC || (write && !o.writable) || a.v < 0 || (u64)a.v > o.size || n > o.size - (u64)a.v)
      return nullptr;
    return &o;
  }
  void putPtr(Obj& o, const Ptr& p) {
    if (!o.inWord.n)
      o.inWord.assign((u32)(o.size / word) + 1, 0);
    o.ptrs.push(p);
    o.inWord[(u32)(p.off / word)] = o.ptrs.n;
  }
  // f(index of an address) for those that [off, off + n) overlaps until it is false
  template <class F>
  bool eachPtr(const Obj& o, u64 off, u64 n, F f) {
    if (!o.ptrs.n || !n)
      return true;
    for (u64 w = (off < word ? 0 : off - word + 1) / word; w <= (off + n - 1) / word; w++)
      if (u32 k = o.inWord[(u32)w])
        if (o.ptrs[k - 1].off < off + n && o.ptrs[k - 1].off + word > off && !f(k - 1))
          return false;
    return true;
  }
  static bool within(const Ptr& p, u64 off, u64 n, u32 word) { return p.off >= off && p.off + word <= off + n; }
  // the addresses that [off, off + n) overlaps go; false if one only partly
  bool dropPtrs(Obj& o, u64 off, u64 n) {
    return eachPtr(o, off, n, [&](u32 k) {
      if (!within(o.ptrs[k], off, n, word))
        return false;
      o.inWord[(u32)(o.ptrs.back().off / word)] = k + 1;
      o.inWord[(u32)(o.ptrs[k].off / word)] = 0;
      o.ptrs[k] = o.ptrs.back();
      o.ptrs.pop();
      return true;
    });
  }
  // f(byte at an offset, its place in a long double's 128 bits)
  template <class F>
  bool longDouble(const Val& a, bool write, F f) {
    const u32 n = M.longDouble == RF_X87 ? 10 : M.longDouble == RF_M68K ? 12
                                                                        : 16;
    Obj* o = at(a, n, write);
    if (!o || (write ? !dropPtrs(*o, (u64)a.v, n) : !eachPtr(*o, (u64)a.v, n, [](u32) { return false; })))
      return false;
    for (u32 j = 0; j < n; j++)
      f(o->data[(u32)a.v + j], realByte(M.longDouble, n, j, M.bigEndian));
    return true;
  }
  RealFmt format(u8 ty) const { return ty == IT_F128 ? (RealFmt)M.longDouble : ty == IT_F64 ? RF_64
                                                                           : ty == IT_F32   ? RF_32
                                                                                            : RF_16; }
  // an operation on or to a long double
  bool extended(const Inst* i, const Vec<Val>& val, Val& r) {
    const u8 from = i->args[0]->ty;
    const u32 bits = i->op != Op::FToI ? intBits(from, M.wordBits) : i->imm ? 2 * M.wordBits
                                                                            : intBits(i->ty, M.wordBits);
    Real x[2], y;
    for (u32 j = 0; j < i->args.n; j++) {
      if (j == countof(x) || val[i->args[j]->id].obj)
        return false;
      const Val& a = val[i->args[j]->id];
      const u64 u = (u64)extConst(a.v, bits, i->sign);
      x[j] = isFloatTy(i->args[j]->ty) ? Real::decode(format(from), (u64)a.v, a.high) : i->sign && a.v < 0 ? Real::of(0 - u, true)
                                                                                                           : Real::of(u);
    }
    switch (i->op) {
    case Op::FAdd: y = x[0] + x[1]; break;
    case Op::FSub: y = x[0] - x[1]; break;
    case Op::FMul: y = x[0] * x[1]; break;
    case Op::FDiv: y = x[0] / x[1]; break;
    case Op::FNeg: y = -x[0]; break;
    case Op::FAbs:
      y = x[0];
      y.neg = false;
      break;
    case Op::FConv:
    case Op::IToF: y = x[0]; break;
    case Op::FEq: r.v = x[0].cmp(x[1]) == 0; return true;
    case Op::FNe: r.v = x[0].cmp(x[1]) != 0; return true;
    case Op::FLt: r.v = x[0].cmp(x[1]) == -1; return true;
    case Op::FLe: r.v = x[0].cmp(x[1]) <= 0; return true;
    case Op::FToI: {
      const Real top = Real::of((u64)1 << (bits - 1)), end = i->sign ? top : top + top;
      if (x[0].kind != Real::Finite || x[0].cmp(end) != -1 ||
          (i->sign ? x[0].cmp(-top) == -1 : x[0].neg && x[0].kind != Real::Zero && x[0].e > 0))
        return false;
      const i64 t = (i64)x[0].trunc();
      r.v = i->imm ? canonW(t >> (i->imm == 2 ? M.wordBits : 0), M.wordBits) : canonW(t, bits);
      return true;
    }
    default: return false;
    }
    r.v = (i64)y.encode(format(i->ty), r.high);
    return true;
  }
  bool load(const Inst* i, const Val& a, Val& r) {
    if (i->ty == IT_F128)
      return !i->vol && longDouble(a, false, [&](u8 x, u32 b) { (b < 8 ? (u64&)r.v : r.high) |= (u64)x << (8 * (b % 8)); });
    const u32 n = i->size;
    Obj* o = at(a, n, false);
    if (!o || i->vol || n > 8 || !n)
      return false;
    const u64 off = (u64)a.v;
    bool whole = true, none = eachPtr(*o, off, n, [&](u32 k) {
                         r = o->ptrs[k].to;
                         whole = o->ptrs[k].off == off && n == word && !isFloatTy(i->ty);
                         return false;
                       });
    if (!none)
      return whole;
    u64 v = 0;
    for (u32 j = 0; j < n; j++)
      v |= (u64)o->data[(u32)off + (M.bigEndian ? n - 1 - j : j)] << (8 * j);
    r.v = isFloatTy(i->ty) ? (i64)v : canonTy(extConst((i64)v, 8 * n, i->sign), i->ty, M.wordBits);
    return true;
  }
  bool store(const Inst* i, const Val& a, const Val& x) {
    if (i->args[1]->ty == IT_F128)
      return !i->vol && longDouble(a, true, [&](u8& d, u32 b) { d = (u8)((b < 8 ? (u64)x.v : x.high) >> (8 * (b % 8))); });
    const u32 n = i->size;
    Obj* o = at(a, n, true);
    if (!o || i->vol || n > 8 || !n || !dropPtrs(*o, (u64)a.v, n) || (x.obj && n != word))
      return false;
    if (x.obj)
      putPtr(*o, Ptr{(u64)a.v, x});
    for (u32 j = 0; j < n; j++)
      o->data[(u32)a.v + (M.bigEndian ? n - 1 - j : j)] = x.obj ? 0 : (u8)((u64)x.v >> (8 * j));
    return true;
  }
  bool copy(const Val& d, const Val& s, const Val& len) {
    const u64 n = (u64)len.v;
    if (len.obj)
      return false;
    if (!n)
      return true;
    steps += n / 8;
    Obj *to = at(d, n, true), *from = at(s, n, false);
    if (!to || !from)
      return false;
    Vec<u8> bytes;
    Vec<Ptr> ptrs;
    for (u64 j = 0; j < n; j++)
      bytes.push(from->data[(u32)((u64)s.v + j)]);
    if (!eachPtr(*from, (u64)s.v, n, [&](u32 k) {
          const Ptr& p = from->ptrs[k];
          ptrs.push(Ptr{p.off - (u64)s.v + (u64)d.v, p.to});
          return within(p, (u64)s.v, n, word);
        }))
      return false;
    if (!dropPtrs(*to, (u64)d.v, n))
      return false;
    for (u64 j = 0; j < n; j++)
      to->data[(u32)((u64)d.v + j)] = bytes[(u32)j];
    for (const Ptr& p : ptrs)
      putPtr(*to, p);
    return true;
  }
  bool fill(const Val& d, const Val& x, const Val& len) {
    const u64 n = (u64)len.v;
    if (len.obj || x.obj)
      return false;
    if (!n)
      return true;
    steps += n / 8;
    Obj* o = at(d, n, true);
    if (!o || !dropPtrs(*o, (u64)d.v, n))
      return false;
    for (u64 j = 0; j < n; j++)
      o->data[(u32)((u64)d.v + j)] = (u8)x.v;
    return true;
  }

  // the C library's and the allocation functions a constant expression may use
  bool library(std::string_view n, const Vec<Val>& a, Vec<Val>& r) {
    const bool sized = a.n && !a[0].obj;
    if (n == DIV21) {
      if (a.n != 3)
        return false;
      u64 h = (u64)a[0].v, l = (u64)a[1].v, d = (u64)a[2].v;
      if (h >= d || a[0].obj || a[1].obj || a[2].obj)
        return false;
      for (u32 k = 0; k < 64; k++) {
        const bool over = h >> 63;
        h = h << 1 | l >> 63;
        l <<= 1;
        if (over || h >= d) {
          h -= d;
          l |= 1;
        }
      }
      r.push(Val{(i64)l, 0});
      r.push(Val{(i64)h, 0});
      return true;
    }
    if (a.n == 3 && (n == "memcpy" || n == "memmove")) {
      r.push(a[0]);
      return copy(a[0], a[1], a[2]);
    }
    if (a.n == 3 && n == "memset") {
      r.push(a[0]);
      return fill(a[0], a[1], a[2]);
    }
    if (a.n == 3 && n == "memcmp" && !a[2].obj) {
      const u64 len = (u64)a[2].v;
      if (!len) {
        r.push(Val{0, 0});
        return true;
      }
      const Obj *x = at(a[0], len, false), *y = at(a[1], len, false);
      auto bytes = [](u32) { return false; };
      if (!x || !y || !eachPtr(*x, (u64)a[0].v, len, bytes) || !eachPtr(*y, (u64)a[1].v, len, bytes))
        return false;
      int cmp = 0;
      for (u64 i = 0; i < len && !cmp; i++) {
        if (++steps > limit)
          return false;
        cmp = x->data[(u32)(a[0].v + i)] - y->data[(u32)(a[1].v + i)];
      }
      r.push(Val{cmp, 0});
      return true;
    }
    if (a.n == 1 && n == "strlen") {
      Val c = a[0];
      Obj* o = at(c, 1, false);
      if (!o)
        return false;
      for (; (u64)c.v < o->data.n; c.v++, steps++) {
        if (steps > limit || !eachPtr(*o, (u64)c.v, 1, [](u32) { return false; }))
          return false;
        if (!o->data[(u32)c.v]) {
          r.push(Val{c.v - a[0].v, 0});
          return true;
        }
      }
      return false;
    }
    if (a.n == 1 && sized && isAlloc(n)) {
      if ((u64)a[0].v / 8 > limit)
        return false;
      r.push(Val{0, add(Obj::HEAP, 0, (u64)a[0].v)});
      return true;
    }
    if (a.n && a.n <= 2 && isFree(n)) {
      if (sized)
        return !a[0].v;
      Obj& o = objs[a[0].obj - 1];
      const bool ok = o.kind == Obj::HEAP && o.live && !a[0].v;
      o.live = false;
      o.data.reset();
      o.ptrs.reset();
      o.inWord.reset();
      return ok;
    }
    return false;
  }

  bool binary(const Inst* i, const Val& a, const Val& b, Val& r) {
    if (!a.obj && !b.obj)
      return foldBinary(i->op, i->args[0]->ty, a.v, b.v, M.wordBits, r.v, (u32)i->imm);
    const bool same = a.obj == b.obj;
    if (i->op == Op::Add && !(a.obj && b.obj)) {
      r = Val{canonW(a.v + b.v, M.wordBits), a.obj | b.obj};
      return true;
    }
    if (i->op == Op::Sub && a.obj && (same || !b.obj)) {
      r = Val{canonW(a.v - b.v, M.wordBits), same ? 0 : a.obj};
      return true;
    }
    if (!isCmp(i->op) || (i->imm && (u32)i->imm < M.wordBits))
      return false;
    if (same)
      return foldBinary(i->op, i->args[0]->ty, a.v, b.v, M.wordBits, r.v);
    const bool eq = i->op == Op::Eq || i->op == Op::Ne;
    if (!a.obj || !b.obj) {
      // an object of this file is not at address 0
      const Val &p = a.obj ? a : b, &z = a.obj ? b : a;
      const Obj& o = objs[p.obj - 1];
      const bool undef = o.kind == Obj::GLOBAL ? M.globals[o.idx].undef && M.globals[o.idx].weak
                                               : o.kind == Obj::FUNC && !body(o.idx)->blocks.n && M.funcs[o.idx]->weak;
      r.v = i->op == Op::Ne;
      return eq && !z.v && !undef && (o.kind == Obj::FUNC || p.v >= 0);
    }
    if (!eq) {
      ordered = true;
      r.v = (a.obj < b.obj) != flip;
      return i->op == Op::LtU || i->op == Op::LeU;
    }
    // past one's end another may begin
    auto inside = [&](const Val& p) {
      const Obj& o = objs[p.obj - 1];
      const u64 size = o.kind == Obj::GLOBAL ? sizeOf(M.globals[o.idx]) : o.kind == Obj::FUNC ? 1
                                                                                              : o.size;
      return p.v >= 0 && (u64)p.v < size;
    };
    r.v = i->op == Op::Ne;
    return inside(a) && inside(b);
  }

  IRFunc* body(u32 f) {
    if (src && (f >= M.funcs.n || !M.funcs[f] || !M.funcs[f]->blocks.n))
      src->func(f);
    return M.funcs[f];
  }
  bool call(IRFunc* f, const Vec<Val>& args, Vec<Val>& rets) {
    if (!f->blocks.n || (M.wordBits == 64 && S(f->name) == DIV21))
      return library(S(f->name), args, rets);
    steps += f->nextId;
    if (f->returnsTwice || depth == DEPTH || steps > limit)
      return false;
    depth++;
    Vec<Val> val;
    Vec<u32> slots;
    val.resize(f->nextId);
    slots.resize(f->slots.n);
    const bool ok = run(f, args, rets, val, slots);
    for (u32 s : slots)
      if (s) {
        objs[s - 1].live = false;
        objs[s - 1].data.reset();
      }
    depth--;
    return ok;
  }

  // a signed result that does not fit, a shift by the width or more: undefined
  // in C and C++, no constant
  bool overflows(const Inst* i, const Vec<Val>& val) const {
    const bool shift = i->op == Op::Shl || i->op == Op::ShrL || i->op == Op::ShrA, div = i->op == Op::DivS || i->op == Op::RemS;
    if (!div && (!i->noOvf || i->ptr || (!shift && i->op != Op::Add && i->op != Op::Sub && i->op != Op::Mul)))
      return false;
    const i64 a = val[i->args[0]->id].v, b = val[i->args[1]->id].v;
    if (shift)
      return (u64)b >= (u64)i->imm;
    return foldOverflows(i->op, a, b, div && !i->imm ? intBits(i->ty, M.wordBits) : (u32)i->imm);
  }

  bool run(IRFunc* f, const Vec<Val>& args, Vec<Val>& rets, Vec<Val>& val, Vec<u32>& slots) {
    Vec<Val> phis, as, res;
    Block *b = f->blocks[0], *from = nullptr;
    for (;;) {
      u32 pred = 0, k = 0;
      while (from && pred < b->preds.n && b->preds[pred] != from)
        pred++;
      phis.clear();
      for (Inst* i : b->insts)
        if (!i->dead && i->op == Op::Phi) {
          if (pred >= i->args.n)
            return false;
          phis.push(val[i->args[pred]->id]);
        }
      Block* next = nullptr;
      for (Inst* i : b->insts) {
        if (i->dead)
          continue;
        if (++steps > limit)
          return false;
        Val r;
        auto arg = [&](u32 j) -> const Val& { return val[i->args[j]->id]; };
        switch (i->op) {
        case Op::Phi: r = phis[k++]; break;
        case Op::Const:
          if (isVecTy(i->ty) || (i->ty == IT_F128 && i->imm))
            return false;
          r.v = i->imm;
          break;
        case Op::Arg:
          if ((u64)i->imm >= args.n)
            return false;
          r = args[(u32)i->imm];
          break;
        case Op::Slot: {
          u32& s = slots[(u32)i->imm];
          if (!s)
            s = add(Obj::LOCAL, 0, f->slots[(u32)i->imm].size);
          r.obj = s;
          break;
        }
        case Op::Global: r.obj = global((u32)i->imm); break;
        case Op::Func: r.obj = func((u32)i->imm); break;
        case Op::Load:
          if (!load(i, arg(0), r))
            return false;
          break;
        case Op::Store:
          if (!store(i, arg(0), arg(1)))
            return false;
          break;
        case Op::MemCopy:
          if (!copy(arg(0), arg(1), arg(2)))
            return false;
          break;
        case Op::MemSet:
          if (!fill(arg(0), arg(1), arg(2)))
            return false;
          break;
        case Op::Select: r = arg(0).obj || arg(0).v ? arg(1) : arg(2); break;
        case Op::Call:
        case Op::CallInd: {
          const bool ind = i->op == Op::CallInd;
          u32 fi = (u32)i->imm;
          if (ind) {
            if (!arg(0).obj || arg(0).v || objs[arg(0).obj - 1].kind != Obj::FUNC)
              return false;
            fi = objs[arg(0).obj - 1].idx;
          }
          as.clear();
          for (u32 j = ind; j < i->args.n; j++)
            as.push(arg(j));
          res.clear();
          if (!call(body(fi), as, res) || (i->ty != IT_VOID && !res.n))
            return false;
          if (i->ty != IT_VOID)
            r = res[0];
          break;
        }
        case Op::CallRes:
          if ((u64)i->imm >= res.n)
            return false;
          r = res[(u32)i->imm];
          break;
        case Op::Br: next = i->tgt[0]; break;
        case Op::CondBr: next = i->tgt[!arg(0).obj && !arg(0).v]; break;
        case Op::Switch: {
          if (arg(0).obj)
            return false;
          u32 t = 0;
          for (u32 j = 1; j < i->args.n && !t; j++)
            if (arg(j).v == arg(0).v)
              t = j;
          next = b->succs[t];
          break;
        }
        case Op::Ret:
          if (i->imm)
            return false;
          for (u32 j = 0; j < i->args.n; j++)
            rets.push(arg(j));
          return true;
        case Op::DbgValue:
        case Op::SlotEnd:
        case Op::Prefetch: break;
        case Op::RotL:
        case Op::RotR:
          if (arg(0).obj || arg(1).obj)
            return false;
          r.v = foldRot(i->op, i->ty, arg(0).v, arg(1).v, (u32)i->imm, M.wordBits);
          break;
        default:
          // (a count's sign: it is never of 0)
          if (!isPure(i->op) || i->vol || isVecTy(i->ty) || (!isPure(i) && !arg(0).v) || overflows(i, val))
            return false;
          if (i->ty == IT_F128 || (i->args.n && i->args[0]->ty == IT_F128)) {
            if (!i->args.n || !extended(i, val, r))
              return false;
          } else if (i->args.n == 2) {
            if (!binary(i, arg(0), arg(1), r))
              return false;
          } else if ((i->op == Op::ZExt || i->op == Op::SExt) && arg(0).obj && i->imm == M.ptrBits) {
            r = Val{extConst(arg(0).v, M.ptrBits, true), arg(0).obj};
          } else if (i->args.n != 1 || arg(0).obj ||
                     !foldUnary(i->op, i->ty, i->args[0]->ty, arg(0).v, i->imm, i->sign, M.wordBits, r.v)) {
            return false;
          }
        }
        val[i->id] = r;
      }
      if (!next)
        return false;
      from = b;
      b = next;
    }
  }

  // the global's new value; false if it holds the address of something temporary
  bool result(Global& out, bool constant) {
    Obj& o = objs[global(self) - 1];
    bool zero = !o.ptrs.n;
    for (u8 b : o.data)
      zero &= !b;
    for (const Ptr& p : o.ptrs) {
      const Obj& to = objs[p.to.obj - 1];
      if (to.kind != Obj::GLOBAL && to.kind != Obj::FUNC)
        return false;
      if (to.kind == Obj::GLOBAL && M.globals[to.idx].tls)
        return false;
      out.refs.push(GlobalRef{(u32)p.off, to.kind == Obj::FUNC, to.idx, p.to.v});
    }
    for (const Obj& ho : objs)
      if (ho.kind == Obj::HEAP && ho.live)
        return false;
    msort(out.refs, [](const GlobalRef& a, const GlobalRef& b) { return a.off < b.off; });
    out.sect = constant ? (out.refs.n ? Global::RELRO : Global::RODATA) : zero ? Global::BSS
                                                                               : Global::DATA;
    if (out.sect != Global::BSS)
      out.data = std::move(o.data);
    return true;
  }
};

bool sameData(const Global& a, const Global& b) {
  if (a.data.n != b.data.n || a.refs.n != b.refs.n)
    return false;
  for (u32 i = 0; i < a.data.n; i++)
    if (a.data[i] != b.data[i])
      return false;
  for (u32 i = 0; i < a.refs.n; i++)
    if (a.refs[i].off != b.refs[i].off || a.refs[i].func != b.refs[i].func || a.refs[i].index != b.refs[i].index ||
        a.refs[i].addend != b.refs[i].addend)
      return false;
  return true;
}

// runs f, which initializes g; the order of unrelated objects may be asked for,
// but not matter
bool initOf(IRModule& M, const Vec<u8>& known, IRFunc* f, u32 g, bool readOnly, u32 steps, ConstSource* src, Global& out) {
  auto attempt = [&](bool flip, Global& r, bool& ordered) {
    Eval e(M, known, g, flip);
    e.limit = steps;
    e.src = src;
    Vec<Val> none, rets;
    const bool ok = e.call(f, none, rets) && e.result(r, readOnly);
    ordered = e.ordered;
    return ok;
  };
  Global again;
  bool ordered = false;
  return attempt(false, out, ordered) && (!ordered || (attempt(true, again, ordered) && sameData(out, again)));
}

}  // namespace

bool isAllocation(std::string_view name) { return isAlloc(name) || isFree(name); }

bool evalConst(IRModule& M, IRFunc* f, u32 g, u32 steps, ConstSource& src, Global& out) {
  return initOf(M, {}, f, g, true, steps, &src, out);
}

void evalInits(IRModule& M, const Vec<StaticInit>& inits) {
  Vec<u8> known;
  known.resize(M.globals.n);
  for (const StaticInit& s : inits) {
    IRFunc* f = M.funcs[s.func];
    Global& g = M.globals[s.global];
    if (g.size / 8 > STEPS || g.undef || g.weak || g.tls)
      continue;
    Global r;
    if (!initOf(M, known, f, s.global, s.readOnly, STEPS, nullptr, r))
      continue;
    g.data = std::move(r.data);
    g.refs = std::move(r.refs);
    g.sect = r.sect;
    known[s.global] = s.isConst;
    releaseBody(f);
    f->dbgVars.reset();
    f->ehPads.reset();
    f->ehTypes.reset();
    f->ehActions.reset();
    f->hasEh = false;
    f->cfgEpoch++;
    f->emitEnd(f->newBlock(nullptr), Op::Ret, IT_VOID, f->loc);
  }
}
