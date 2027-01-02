// rivr - SSA optimizations: scalar, CFG, CSE, threading, narrowing and layout
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "graph.h"
#include "opt.h"

namespace {
struct ConstCacheEnt {
  i64 v;
  u8 ty;
  Inst* inst;
};
struct ConstCache {
  IRFunc* f = nullptr;
  Block* entry = nullptr;
  Vec<ConstCacheEnt> tab;
  u32 used = 0;

  void reset(IRFunc* fn, Block* b) {
    f = fn;
    entry = b;
    used = 0;
    if (tab.n)
      memset(tab.p, 0, (size_t)tab.n * sizeof(ConstCacheEnt));
  }
  static u64 hash(i64 v, u8 ty) {
    u64 h = (u64)v ^ ((u64)ty * 0x9E3779B97F4A7C15ull);
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdull;
    h ^= h >> 33;
    return h;
  }
  void rehash(u32 cap) {
    Vec<ConstCacheEnt> nt;
    nt.resize(cap);
    memset(nt.p, 0, (size_t)cap * sizeof(ConstCacheEnt));
    u32 mask = cap - 1;
    for (u32 i = 0; i < tab.n; i++) {
      if (!tab[i].inst)
        continue;
      u32 s = (u32)hash(tab[i].v, tab[i].ty) & mask;
      while (nt[s].inst)
        s = (s + 1) & mask;
      nt[s] = tab[i];
    }
    tab = std::move(nt);
  }
  static Inst* insertEntry(IRFunc* fn, Block* b, i64 v, u8 ty) {
    u32 pos = 0;
    while (pos < b->insts.n) {
      Op op = b->insts[pos]->op;
      if (op == Op::Arg || op == Op::Slot || op == Op::Phi || op == Op::DbgValue)  // -g must not move it
        pos++;
      else
        break;
    }
    Inst* k = fn->newConst(v, ty, b, IRFunc::zeroLoc);
    b->insts.insert(pos, k);
    return k;
  }
  // whether c still comes before at, in b: passes that order a block's
  // work (earlyCallTargets, phiUsesFirst) move instructions above constants
  static bool before(Block* b, Inst* c, Inst* at) {
    for (Inst* i : b->insts)
      if (i == c || i == at)
        return i == c;
    return false;
  }
  Inst* getOrInsert(IRFunc* fn, Block* b, i64 v, u8 ty, Inst* at) {
    if (f != fn || entry != b)
      reset(fn, b);
    if (!tab.n)
      rehash(64);
    else if ((used + 1) * 2 >= tab.n)
      rehash(tab.n * 2);
    u32 mask = tab.n - 1;
    u32 s = (u32)hash(v, ty) & mask;
    for (;;) {
      ConstCacheEnt& e = tab[s];
      if (!e.inst) {
        Inst* k = insertEntry(fn, b, v, ty);
        e = ConstCacheEnt{v, ty, k};
        used++;
        return k;
      }
      if (e.v == v && e.ty == ty) {
        Inst* c = e.inst;
        if (!c->dead && c->op == Op::Const && c->ty == ty && c->imm == v && c->bb == b && (at->bb != b || before(b, c, at)))
          return c;
        e.inst = insertEntry(fn, b, v, ty);
        return e.inst;
      }
      s = (s + 1) & mask;
    }
  }
  void clear() {
    f = nullptr;
    entry = nullptr;
    used = 0;
    if (tab.cap > 256)
      tab.reset();
    else if (tab.n)
      memset(tab.p, 0, (size_t)tab.n * sizeof(ConstCacheEnt));
  }
};
static thread_local ConstCache optConstCache;
}  // namespace

Opt::Opt(IRModule& m, IRFunc* fn) : M(&m), f(fn) { optConstCache.f = nullptr; }
Opt::~Opt() {}

static void detachArgs(Opt& O, Inst* i, bool doKill) {
  SmallVec<Inst*, 2> oldArgs;
  if (O.simpActive)
    for (Inst* a : i->args)
      oldArgs.push(a);
  if (doKill)
    killInst(i);
  else
    dropArgs(i);
  for (Inst* a : oldArgs)
    if (!a->dead && irRealUsers(a, 3) <= 2)
      for (Inst* u : a->users)
        O.simpPush(u);
}

RIVR_NOINLINE void Opt::kill(Inst* i) {
  detachArgs(*this, i, true);
  changed = true;
}

RIVR_NOINLINE void Opt::replace(Inst* i, Inst* by) {
  if (simpActive) {
    simpPush(by);
    for (Inst* u : i->users)
      simpPush(u);
  }
  readMore(by, demand(i));
  replaceAllUses(i, by);
  kill(i);
}

// turns i into a constant in place, keeping its users and position
RIVR_NOINLINE void Opt::toConst(Inst* i, i64 v, u8 ty) {
  bool mem = isMemOrAddrOp(i->op);
  for (Inst* u : i->users)
    mem |= isMemOrAddrOp(u->op);
  if (mem)
    memEpoch++;
  detachArgs(*this, i, false);
  i->op = Op::Const;
  i->ty = ty;
  i->imm = ty == IT_W ? canonW(v, M->wordBits) : v;
  i->size = 0;
  i->sign = false;
  i->ptr = false;
  i->tc = TC_ANY;
  i->aux = 0;
  i->noOvf = false;
  i->lowBits = 0;
  i->zeroAbove = i->signBits = 0;
  changed = true;
}

// a new constant right before at, in its block (for callers that track block indices)
RIVR_NOINLINE Inst* Opt::constBefore(Inst* at, i64 v, u8 ty) {
  Inst* k = f->newConst(v, ty, at->bb, at->loc);
  at->bb->insts.insert(indexOf(at->bb, at), k);
  return k;
}

static Inst* entryConst(IRFunc* f, Inst* at, i64 v, u8 ty) {
  if (!isFloatTy(ty) && f->blocks.n && f->blocks[0]->insts.n)
    return optConstCache.getOrInsert(f, f->blocks[0], v, ty, at);
  Inst* k = f->newConst(v, ty, at->bb, at->loc);
  at->bb->insts.insert(Opt::indexOf(at->bb, at), k);
  return k;
}

RIVR_NOINLINE void Opt::setArg(Inst* i, u32 n, Inst* v, bool remove) {
  if (remove)
    removeUser(i->args[n], i);
  i->args[n] = v;
  v->users.push(i);
  readArg(i, n);
  if (i->args.n == 2 && ((n == 1 && (i->op == Op::And || i->op == Op::Shl || i->op == Op::ShrL || i->op == Op::ShrA)) ||
                         (n == 0 && i->op == Op::And)))
    readArg(i, 1 - n);
}

RIVR_NOINLINE void Opt::addArg(Inst* i, Inst* v) {
  ::addArg(i, v);
  readArg(i, i->args.n - 1);
}

bool Opt::binary(Op o) {
  return (o >= Op::Add && o <= Op::RotR) || isCmp(o) || (o >= Op::FAdd && o <= Op::FDiv) || isFCmp(o) ||
         o == Op::UAddSat || (o >= Op::SMin && o <= Op::UMax) || o == Op::MulHU || o == Op::MulHS || o == Op::MulHRS || o == Op::Clmul || o == Op::ClmulH;
}

bool Opt::unary(Op o) {
  switch (o) {
  case Op::Neg:
  case Op::Not:
  case Op::SExt:
  case Op::ZExt:
  case Op::FNeg:
  case Op::IToF:
  case Op::FToI:
  case Op::FConv:
  case Op::FSqrt:
  case Op::FAbs:
  case Op::FRound:
  case Op::FRint:
  case Op::Ext64:
  case Op::Trunc64:
  case Op::Bitcast:
  case Op::Bswap:
  case Op::Clz:
  case Op::Ctz:
  case Op::Popcnt:
  case Op::BitRev:
  case Op::Abs:
  case Op::ZBytes:
    return true;
  default: return false;
  }
}

// !(a < b) is b <= a for integers, !(a == b) is a != b for floats
RIVR_NOINLINE bool Opt::invert(Inst* c) {
  c->touched = true;
  switch (c->op) {
  case Op::Eq: c->op = Op::Ne; return true;
  case Op::Ne: c->op = Op::Eq; return true;
  case Op::FEq: c->op = Op::FNe; return true;
  case Op::FNe: c->op = Op::FEq; return true;
  case Op::LtS: c->op = Op::LeS; break;
  case Op::LeS: c->op = Op::LtS; break;
  case Op::LtU: c->op = Op::LeU; break;
  case Op::LeU: c->op = Op::LtU; break;
  default: return false;
  }
  std::swap(c->args[0], c->args[1]);
  return true;
}

// the n bytes of read-only data at global g + off in target byte order,
// false outside its data
RIVR_NOINLINE bool Opt::rodata(u32 g, i64 off, u32 n, u64& v) {
  const Global& gl = M->globals[g];
  if (gl.sect != Global::RODATA || gl.undef || gl.refs.n || off < 0 || (u64)off + n > gl.data.n || n > 8)
    return false;
  v = 0;
  for (u32 k = 0; k < n; k++) {
    u64 b = gl.data[(u32)off + (M->bigEndian ? k : n - 1 - k)];
    v = v << 8 | b;
  }
  return true;
}

// resolve a function pointer at constant offset off in read-only / relro data,
// following Select and Phi when every incoming vtable/table agrees on the target
RIVR_NOINLINE bool Opt::rodataFunc(Inst* b, i64 off, u32& fnIdx, u32 depth, Inst** seen, u32 nseen) {
  if (depth > 4)
    return false;
  if (b->op == Op::Global) {
    const Global& gl = M->globals[(u32)b->imm];
    if (gl.sect == Global::RELRO || gl.sect == Global::RODATA)
      for (const GlobalRef& r : gl.refs)
        if (r.func && !r.addend && (i64)r.off == off) {
          fnIdx = r.index;
          return true;
        }
    return false;
  }
  if (b->op == Op::Select) {
    u32 f1 = 0, f2 = 0;
    if (!rodataFunc(b->args[1], off, f1, depth + 1, seen, nseen) ||
        !rodataFunc(b->args[2], off, f2, depth + 1, seen, nseen) || f1 != f2)
      return false;
    fnIdx = f1;
    return true;
  }
  if (b->op == Op::Phi && b->args.n && seen && nseen < 8) {
    seen[nseen] = b;
    bool have = false;
    u32 res = 0;
    for (Inst* a : b->args) {
      bool cyc = false;
      for (u32 k = 0; k <= nseen; k++)
        if (seen[k] == a) {
          cyc = true;
          break;
        }
      if (cyc)
        continue;
      u32 fi = 0;
      if (!rodataFunc(a, off, fi, depth + 1, seen, nseen + 1))
        return false;
      if (have && fi != res)
        return false;
      res = fi;
      have = true;
    }
    if (!have)
      return false;
    fnIdx = res;
    return true;
  }
  return false;
}

// a load of read-only data at a constant address is its value; of a
// function's address in relocated read-only data (a vtable) the function
RIVR_NOINLINE bool Opt::foldLoad(Inst* i) {
  if (i->vol)
    return false;
  i64 off;
  Inst* b = addrBase(i->args[0], off);
  u64 v;
  if (i->ty == IT_W && i->size * 8u == M->ptrBits && (M->ptrBits == M->wordBits || i->sign == M->ptrSigned)) {
    u32 fnIdx = 0;
    Inst* seen[8];
    // a PIC object names a function that another module may define only in calls
    auto onlyCalled = [&](const IRFunc& fn) {
      for (Inst* u : i->users) {
        if (u->op == Op::DbgValue)
          continue;
        if (u->op != Op::CallInd || !sameCallSig(fn.abi, M->sigs[(u32)u->imm]))
          return false;
        for (u32 k = 0; k < u->args.n; k++)
          if ((u->args[k] == i) != !k)
            return false;
      }
      return true;
    };
    if (rodataFunc(b, off, fnIdx, 0, seen, 0) && !(M->funcs[fnIdx]->imported && (M->dynamic || M->funcs[fnIdx]->weak)) &&
        (!M->interpose || !(M->funcs[fnIdx]->imported || M->funcs[fnIdx]->exported) || onlyCalled(*M->funcs[fnIdx]))) {
      i->op = Op::Func;
      i->imm = fnIdx;
      dropArgs(i);
      i->size = 0;
      changed = true;
      return true;
    }
  }
  if (b->op != Op::Global || !rodata((u32)b->imm, off, i->size, v))
    return false;
  if (isFloatTy(i->ty)) {
    toConst(i, (i64)v, i->ty);
    return true;
  }
  if (i->ty != IT_W)
    return false;
  toConst(i, extConst((i64)v, i->size * 8, i->sign), IT_W);
  return true;
}

// Closed-world single-target vtable devirtualization (Rapid Type Analysis):
// in a whole program (M.hasMain), a virtual call (CallInd of a TC_RO vtable
// slot load) whose slot offset and signature match only one function across
// all instantiated vtables in M becomes a direct Call.
RIVR_NOINLINE bool Opt::devirtCall(Inst* i) {
  if (!M->wholeProgram || i->args.n < 2 || (u32)i->imm >= M->sigs.n)
    return false;
  Inst* ld = i->args[0];
  if (ld->op != Op::Load || ld->vol || ld->tc != TC_RO || ld->ty != IT_W || ld->size * 8u != M->ptrBits)
    return false;
  i64 off = 0;
  Inst* base = addrBase(ld->args[0], off);
  if (base->op != Op::Load || base->vol || base->ty != IT_W || base->size * 8u != M->ptrBits)
    return false;
  if (off < 0 || (u64)off % (M->ptrBits / 8) != 0)
    return false;
  const CallSig& sig = M->sigs[(u32)i->imm];
  u32 cand = ~0u;
  for (u32 gi = 0; gi < M->globals.n; gi++) {
    const Global& gl = M->globals[gi];
    std::string_view nm = S(gl.name);
    if (nm.size() >= 4 && svSub(nm, 0, 4) == "_ZTV")
      return false;
    if (gi < M->escapes.n && !M->escapes[gi])
      continue;
    if (gl.sect != Global::RELRO && gl.sect != Global::RODATA)
      continue;
    if (nm.size() <= 7 || svSub(nm, nm.size() - 7) != ".vtable")
      continue;
    if (gl.undef)
      return false;
    for (const GlobalRef& r : gl.refs) {
      if (!r.func || r.addend || (i64)r.off != off)
        continue;
      if (r.index >= M->funcs.n || !sameCallSig(M->funcs[r.index]->abi, sig))
        continue;
      if (cand == ~0u)
        cand = r.index;
      else if (cand != r.index)
        return false;
    }
  }
  if (cand == ~0u || (M->funcs[cand]->imported && M->funcs[cand]->weak))
    return false;
  i->op = Op::Call;
  i->imm = cand;
  removeUser(ld, i);
  i->args.erase(0);
  changed = true;
  return true;
}

namespace {
// Opt::BoundsEnt::st
enum : u8 { DONE,
            OPEN,
            IN,
            QUEUED };
// The bits of a select's arm k, itself at most `u`, where its own condition
// compared that value with a constant: x <u K ? x : y.
static u32 chosenBits(Inst* sel, u32 k, u32 u) {
  Inst *c = sel->args[0], *v = sel->args[k];
  if (c->op != Op::LtU && c->op != Op::LeU)
    return u;
  Inst *x = c->args[k - 1], *lim = c->args[2 - k];
  if (!Opt::isC(lim) || lim->imm < 0)
    return u;
  // The arm taken where the test holds has x on its left, the other one on its right.
  u64 m = (u64)lim->imm;
  if ((c->op == Op::LtU) == (k == 1) && !m--)
    return 0;
  auto ext = [](Inst* i) { return (i->op == Op::ZExt || i->op == Op::SExt) && i->imm == 32; };
  auto low = [&](Inst* i) { return ext(i) ? i->args[0] : i; };
  if ((v == x && !c->imm) || (m <= 0x7fffffff && low(v) == low(x) && (ext(v) || u <= 32)))
    return m ? 64u - (u32)__builtin_clzll(m) : 0u;
  return u;
}
// x is q + m or p - m, m = d & d >> W - 1 of the exact d = p - q: the smaller
// or larger one (Expander::exactMinMax); a constant q is d's, negated
static bool differenceMinMax(u32 W, Inst* x, Inst*& p, Inst*& q) {
  for (u32 k = x->op == Op::Sub; k < 2; k++) {
    Inst *m = x->args[k], *o = x->args[1 - k];
    if (m->op != Op::And)
      continue;
    for (u32 j = 0; j < 2; j++) {
      Inst *d = m->args[j], *s = m->args[1 - j];
      if (s->op != Op::ShrA || s->args[0] != d || !Opt::isC(s->args[1]) || s->args[1]->imm != W - 1 ||
          (d->op != Op::Sub && (d->op != Op::Add || !Opt::isC(d->args[1]))))
        continue;
      p = d->args[0];
      q = d->args[1];
      if (x->op == Op::Sub ? o == p : d->op == Op::Sub ? o == q
                                                       : Opt::isC(o) && (u64)o->imm == 0 - (u64)q->imm)
        return true;
    }
  }
  return false;
}
// of an address in a register, narrower than it
Opt::ValBounds pointerBounds(const IRModule& M) {
  return Opt::ValBounds{(u8)(M.ptrSigned ? M.wordBits : M.ptrBits), (u8)(M.ptrBits + !M.ptrSigned)};
}
// from the operands' entries of tab, or unknown operands without one
RIVR_NOINLINE static Opt::ValBounds boundsOfCore(const IRModule& M, Inst* x, const Opt::BoundsEnt* tab) {
  const u32 W = M.wordBits;
  auto of = [&](Inst* a) -> Opt::ValBounds {
    return tab && a->ty == IT_W ? tab[a->id].b : Opt::ValBounds{(u8)W, (u8)W};
  };
  auto arg = [&](u32 k) { return of(x->args[k]); };
  auto bitsOf = [](u64 v) { return v ? 64u - (u32)__builtin_clzll(v) : 0u; };
  auto max2 = [](u32 a, u32 b) { return a > b ? a : b; };
  auto min2 = [](u32 a, u32 b) { return a < b ? a : b; };
  u32 u = W, s = W;
  if (Inst* p, * q; (x->op == Op::Add || x->op == Op::Sub) && differenceMinMax(W, x, p, q)) {
    Opt::ValBounds a = of(p), b = of(q);
    if (Opt::isC(q) && x->op == Op::Add)
      b = of(x->args[Opt::isC(x->args[1])]);
    if (a.s < W && b.s < W && !(Opt::isC(q) && x->op == Op::Sub))
      return Opt::ValBounds{(u8)max2(a.u, b.u), (u8)max2(a.s, b.s)};
  }
  switch (x->op) {
  case Op::ZExt: {
    Opt::ValBounds a = arg(0);
    u = min2(a.u, (u32)x->imm);
    break;
  }
  case Op::SExt: {
    Opt::ValBounds a = arg(0);
    u = a.u < x->imm ? (u32)a.u : W;
    s = min2(a.s, (u32)x->imm);
    break;
  }
  case Op::And: {
    Opt::ValBounds a = arg(0), b = arg(1);
    u = min2(a.u, b.u);
    s = max2(a.s, b.s);
    break;
  }
  case Op::Or:
  case Op::Xor: {
    Opt::ValBounds a = arg(0), b = arg(1);
    u = max2(a.u, b.u);
    s = max2(a.s, b.s);
    break;
  }
  case Op::Select: {
    Opt::ValBounds a = arg(1), b = arg(2);
    if (x->ty == IT_W) {
      a.u = (u8)min2(a.u, chosenBits(x, 1, a.u));
      b.u = (u8)min2(b.u, chosenBits(x, 2, b.u));
      a.s = (u8)min2(a.s, a.u + 1u);
      b.s = (u8)min2(b.s, b.u + 1u);
    }
    u = max2(a.u, b.u);
    s = max2(a.s, b.s);
    break;
  }
  case Op::Add: {
    Opt::ValBounds a = arg(0), b = arg(1);
    u = max2(a.u, b.u) + 1;
    s = max2(a.s, b.s) + 1;
    if (x->ptr && x->noOvf) {
      Opt::ValBounds p = pointerBounds(M);
      u = min2(u, p.u);
      s = min2(s, p.s);
    }
    break;
  }
  case Op::Sub: {  // c - x of an x at most c is at most c
    Opt::ValBounds a = arg(0), b = arg(1);
    Inst* c = x->args[0];
    if (Opt::isC(c) && c->imm >= 0 && b.u < W && (u64)c->imm >= lowMask(b.u))
      u = bitsOf((u64)c->imm);
    s = max2(a.s, b.s) + 1;
    break;
  }
  case Op::Neg: {
    s = (u32)arg(0).s + 1;
    break;
  }
  case Op::Not: {
    s = arg(0).s;
    break;
  }
  case Op::UAddSat: {
    Opt::ValBounds a = arg(0), b = arg(1);
    u = min2(max2(a.u, b.u) + 1, (u32)x->imm);
    break;
  }
  case Op::Abs: {
    Opt::ValBounds a = arg(0);
    // |x| of k signed bits fits in k unsigned bits when k < W
    u = min2(a.u, a.s);
    s = (u32)a.s + 1;
    break;
  }
  case Op::Bswap:
  case Op::BitRev:
  case Op::Clmul:
  case Op::ClmulH: u = (u32)x->imm; break;
  case Op::RotL:
  case Op::RotR:
    if ((u32)x->imm && (u32)x->imm < W)
      u = (u32)x->imm;
    break;
  case Op::Clz:
  case Op::Ctz:
  case Op::Popcnt: u = bitsOf((u64)x->imm - x->sign); break;
  case Op::ZBytes: u = W / 8; break;
  case Op::Crc32: u = 32; break;
  case Op::UMin: {
    Opt::ValBounds a = arg(0), b = arg(1);
    u = min2(a.u, b.u);
    s = max2(a.s, b.s);
    break;
  }
  case Op::UMax: {
    Opt::ValBounds a = arg(0), b = arg(1);
    u = max2(a.u, b.u);
    s = max2(a.s, b.s);
    break;
  }
  case Op::SMin:
  case Op::SMax: {
    Opt::ValBounds a = arg(0), b = arg(1);
    if (a.u < W && b.u < W)
      u = x->op == Op::SMin ? min2(a.u, b.u) : max2(a.u, b.u);
    else if (x->op == Op::SMax && (a.u < W || b.u < W))
      u = max2(a.u < W ? (u32)a.u : a.s ? (u32)a.s - 1
                                        : W,
               b.u < W ? (u32)b.u : b.s ? (u32)b.s - 1
                                        : W);
    s = max2(a.s, b.s);
    break;
  }
  case Op::Mul: {
    Opt::ValBounds a = arg(0), b = arg(1);
    u = (u32)a.u + b.u;
    s = (u32)a.s + b.s;
    break;
  }
  case Op::ShrL:
    if (Opt::isC(x->args[1]) && (u64)x->args[1]->imm < W) {
      u32 a = arg(0).u, c = (u32)x->args[1]->imm;
      u = a > c ? a - c : 0;
    }
    break;
  case Op::ShrA:
    if (Opt::isC(x->args[1]) && (u64)x->args[1]->imm < W) {
      Opt::ValBounds a = arg(0);
      u32 c = (u32)x->args[1]->imm;
      if (a.u < W)
        u = a.u > c ? a.u - c : 0;
      s = a.s > c ? a.s - c : 1;
    }
    break;
  case Op::Shl:
    if (Opt::isC(x->args[1]) && (u64)x->args[1]->imm < W) {
      Opt::ValBounds a = arg(0);
      u32 c = (u32)x->args[1]->imm;
      u = (u32)a.u + c;
      s = (u32)a.s + c;
    }
    break;
  case Op::DivU: {
    u32 a = arg(0).u;
    u = x->imm && a > x->imm ? (u32)x->imm : a;
    break;
  }
  case Op::DivS:
  case Op::RemS:
    if (x->imm == 32)
      s = 32;
    break;
  case Op::RemU: {
    u32 r = x->imm ? (u32)x->imm : W, a = arg(0).u, b = arg(1).u;
    if (Opt::isC(x->args[1])) {
      u32 w = x->imm ? (u32)x->imm : W;
      u64 dv = (u64)x->args[1]->imm & lowMask(w);
      if (dv > 0) {
        u32 bw = bitsOf(dv - 1);
        if (bw < r)
          r = bw;
      }
    }
    u = min2(r, min2(a, b));
    break;
  }
  case Op::Bitcast: {
    u8 st = x->args[0]->ty;
    u = st == IT_F32 ? 32 : st == IT_F16 ? 16
                                         : W;
    break;
  }
  case Op::Phi: {
    u = 0;
    s = 0;
    for (u32 k = 0; k < x->args.n; k++)
      if (x->args[k] != x) {
        Opt::ValBounds a = arg(k);
        u = max2(u, a.u);
        s = max2(s, a.s);
      }
    break;
  }
  default: break;
  }
  if (u > W)
    u = W;
  if (u < W && u + 1 < s)
    s = u + 1;
  if (s > W)
    s = W;
  return Opt::ValBounds{(u8)u, (u8)s};
}
static bool leafBounds(const IRModule& M, Inst* x, Opt::ValBounds& out) {
  const u32 W = M.wordBits;
  Op op = x->op;
  if (op == Op::Const) {
    u32 u = x->imm >= 0 ? (x->imm ? 64u - (u32)__builtin_clzll((u64)x->imm) : 0u) : W;
    u64 av = x->imm < 0 ? ~(u64)x->imm : (u64)x->imm;
    u32 s = av ? 65u - (u32)__builtin_clzll(av) : 1u;
    if (u > W)
      u = W;
    if (u < W && u + 1 < s)
      s = u + 1;
    if (s > W)
      s = W;
    out = Opt::ValBounds{(u8)u, (u8)s};
    return true;
  }
  if (isCmp(op) || isFCmp(op)) {
    out = Opt::ValBounds{1, 2};
    return true;
  }
  if (op == Op::Load || op == Op::LoadTrap || op == Op::Arg || op == Op::Call || op == Op::CallInd) {
    u32 bits = x->size * 8u;
    out = bits && bits < W ? Opt::ValBounds{(u8)(x->sign ? W : bits), (u8)(bits + !x->sign)}
                           : Opt::ValBounds{(u8)W, (u8)W};
    return true;
  }
  if (M.ptrBits < W && (op == Op::Slot || op == Op::Global || op == Op::Func || isVaArea(op))) {
    out = pointerBounds(M);
    return true;
  }
  if (op == Op::Slot || op == Op::Global || op == Op::Func ||
      op == Op::Syscall) {
    out = Opt::ValBounds{(u8)W, (u8)W};
    return true;
  }
  return false;
}
}  // namespace

Opt::ValBounds Opt::boundsOf(Inst* x) {
  ValBounds leaf;
  return leafBounds(*M, x, leaf) ? leaf : boundsOfCore(*M, x, nullptr);
}

// entries of an older IR end with their generation (inside simplify() they stay: wKeep)
void Opt::syncBounds() {
  if (wEpoch != irEpoch && !(wKeep && wEpoch)) {
    wEpoch = irEpoch;
    if (!++bGen) {
      btab.clear();
      bGen = 1;
    }
  }
  if (btab.n < f->nextId) {
    btab.resize(f->nextId);
    bLow.resize(f->nextId);
  }
}

// a's bounds are known: found before, or by its operation alone
bool Opt::boundsKnown(Inst* a) {
  BoundsEnt& e = btab[a->id];
  ValBounds leaf{(u8)M->wordBits, (u8)M->wordBits};
  if (e.gen != bGen && (a->dead || leafBounds(*M, a, leaf)))
    e = BoundsEnt{leaf, bGen, DONE};
  return e.gen == bGen && e.st == DONE;
}

// The bounds of x and of what it is computed from: the operand graph's strongly connected components in
// topological order (Tarjan, SIAM J. Comput. 1972), a cyclic one iterated up from below with its phis
// rounded up (widening: Cousot and Cousot, POPL 1977), then down with them exact (narrowing).
RIVR_NOINLINE void Opt::solveBounds(Inst* root) {
  struct Frame {
    Inst* x;
    u32 k, idx;
  };
  static thread_local Vec<Frame> dfs;
  static thread_local Vec<Inst*> open, wl;
  const u8 W = (u8)M->wordBits;
  BoundsEnt* tab = btab.p;
  u32* low = bLow.p;
  u32 next = 0;
  auto enter = [&](Inst* x) {
    tab[x->id] = BoundsEnt{ValBounds{0, 0}, bGen, OPEN};
    low[x->id] = next;
    open.pushFast(x);
    dfs.pushFast(Frame{x, 0, next++});
  };
  enter(root);
  while (dfs.n) {
    Frame& fr = dfs.back();
    Inst* x = fr.x;
    if (fr.k < x->args.n) {
      Inst* a = x->args[fr.k++];
      if (a->ty != IT_W || a == x || boundsKnown(a))
        continue;
      if (tab[a->id].gen != bGen)
        enter(a);
      else if (low[a->id] < low[x->id])
        low[x->id] = low[a->id];
      continue;
    }
    u32 idx = fr.idx;
    dfs.pop();
    if (dfs.n && low[x->id] < low[dfs.back().x->id])
      low[dfs.back().x->id] = low[x->id];
    if (low[x->id] != idx)
      continue;
    // x roots a component: alone, its operands are final
    u32 first = open.n - 1;
    while (open[first] != x)
      first--;
    u32 nm = open.n - first;
    if (nm == 1)
      tab[x->id].b = boundsOfCore(*M, x, tab);
    // Where an operation adds bits, phis above 8 bits take 16, 32 or W on the way up: few steps to a
    // fixed point above the least one. Both fixed points are unique: the same result in any order
    // (whatever was asked first).
    bool rounded = nm > 1, grows = false;
    for (u32 j = first; j < open.n && nm > 1; j++) {
      Op o = open[j]->op;
      grows |= o == Op::Add || o == Op::Sub || o == Op::Mul || o == Op::Shl || o == Op::Neg || o == Op::Abs || o == Op::UAddSat;
    }
    for (u32 down = 0; down < 2 && rounded; down++) {
      rounded = false;
      for (u32 j = first; j < open.n; j++) {
        Inst* m = open[j];
        if (!down && m->op == Op::Phi) {
          // (above its inductionWidth, the bits it is exact up to: none if it counts)
          low[m->id] = inductionWidth(m) | (grows ? 8 : W) << 8;
          for (Inst* a : m->args)
            if ((a->op == Op::Add || a->op == Op::Sub) && (a->args[0] == m || a->args[1] == m))
              low[m->id] &= 255;
        }
        tab[m->id].st = QUEUED;
        wl.pushFast(m);
      }
      while (wl.n) {
        Inst* m = wl.back();
        wl.pop();
        BoundsEnt& e = tab[m->id];
        ValBounds v = boundsOfCore(*M, m, tab), cur = e.b;
        e.st = IN;
        if (m->op == Op::Phi) {
          auto wide = [&](u8 b) -> u8 {
            u8 r = 8;
            while (r < b)
              r *= 2;
            return down || b <= low[m->id] >> 8 ? b : std::min(r, W);
          };
          rounded |= wide(v.u) != v.u || wide(v.s) != v.s;
          v.u = std::min((u32)wide(v.u), low[m->id] & 255);
          v.s = v.u < W && v.u + 1 < wide(v.s) ? v.u + 1 : wide(v.s);
        }
        v.u = down ? std::min(v.u, cur.u) : std::max(v.u, cur.u);
        v.s = down ? std::min(v.s, cur.s) : std::max(v.s, cur.s);
        if (v == cur)
          continue;
        e.b = v;
        auto again = [&](Inst* u) {
          if (!u->dead && u->ty == IT_W && tab[u->id].gen == bGen && tab[u->id].st == IN) {
            tab[u->id].st = QUEUED;
            wl.pushFast(u);
          }
        };
        for (Inst* u : m->users) {
          again(u);
          // differenceMinMax reads the operands of the difference
          if (u->op == Op::Sub || u->op == Op::Add)
            for (Inst* k : u->users)
              if (k->op == Op::And)
                for (Inst* y : k->users)
                  again(y);
        }
      }
    }
    for (u32 j = first; j < open.n; j++)
      tab[open[j]->id].st = DONE;
    open.n = first;
  }
  trimVec(dfs);
  trimVec(open);
  trimVec(wl);
}

Opt::ValBounds Opt::bounds(Inst* x) {
  u8 W = (u8)M->wordBits;
  ValBounds leaf{W, W};
  if (x->ty != IT_W)
    return leaf;
  syncBounds();
  if (btab[x->id].gen != bGen) {
    // (debug markers are no users: -g must not change the code)
    if (leafBounds(*M, x, leaf) || x->dead || !hasRealUser(x))
      return leaf;
    bool ready = true;
    for (Inst* a : x->args)
      ready &= a->ty != IT_W || a == x || boundsKnown(a);
    if (ready)
      btab[x->id] = BoundsEnt{boundsOfCore(*M, x, btab.p), bGen, DONE};
    else
      solveBounds(x);
  }
  return btab[x->id].b;
}

// masked compare (x & m) == c (or !=) as a range compare when the matching
// values form one interval at an unsigned or signed domain boundary
RIVR_NOINLINE bool Opt::foldMaskedCmp(Inst* i) {
  if ((i->op != Op::Eq && i->op != Op::Ne) || i->ty != IT_W || i->imm)
    return false;
  Inst *a = i->args[0], *b = i->args[1];
  if (isC(a) && !isC(b))
    std::swap(a, b);
  if (!isC(b) || a->op != Op::And || a->ty != IT_W)
    return false;
  Inst *x = a->args[0], *km = a->args[1];
  if (isC(x) && !isC(km))
    std::swap(x, km);
  if (!isC(km) || isC(x))
    return false;
  u32 W = M->wordBits;
  u64 wmask = lowMask(W), m = (u64)km->imm & wmask, c = (u64)b->imm & wmask;
  bool eq = i->op == Op::Eq;
  if (c & ~m) {
    toConst(i, eq ? 0 : 1, IT_W);
    return true;
  }
  ValBounds bx = bounds(x);
  u32 uw = bx.u;
  u64 umask = bx.uMask(), mw = m & umask;
  if (c & ~mw) {
    toConst(i, eq ? 0 : 1, IT_W);
    return true;
  }
  if (!mw) {
    toConst(i, (c == 0) == eq ? 1 : 0, IT_W);
    return true;
  }
  auto rewrite = [&](Op op, Inst* lhs, Inst* rhs) {
    i->op = op;
    setArg(i, 0, lhs);
    setArg(i, 1, rhs);
    changed = true;
    return true;
  };
  auto k = [&](i64 v) { return entryConst(f, i, canonW(v, W), IT_W); };
  // signed comparison on v (sign-extended from bw bits)
  auto emitSigned = [&](Inst* v, u32 bw, u32 shift, u64 cv, bool isEq) -> bool {
    u64 sbit = 1ull << (bw - 1), step = 1ull << shift;
    if (cv == sbit) {
      u64 smin = bw == 64 ? (1ull << 63) : (~0ull << (bw - 1));
      i64 bound = canonW((i64)(smin + step), W);
      if (!bound)
        return isEq ? rewrite(Op::LtS, v, k(0)) : rewrite(Op::LeS, k(0), v);
      return isEq ? rewrite(Op::LtS, v, k(bound)) : rewrite(Op::LtS, k(bound - 1), v);
    }
    if (cv == sbit - step) {
      if (!cv)
        return isEq ? rewrite(Op::LeS, k(0), v) : rewrite(Op::LtS, v, k(0));
      return isEq ? rewrite(Op::LtS, k((i64)(cv - 1)), v) : rewrite(Op::LtS, v, k((i64)cv));
    }
    return false;
  };
  // x already sign-extended from sw bits (including full-width words)
  u32 sw = bx.s;
  if (sw < W && !(m & lowMask(sw - 1))) {
    if (c == 0)
      return eq ? rewrite(Op::LeS, k(0), x) : rewrite(Op::LtS, x, k(0));
    if (c == m)
      return eq ? rewrite(Op::LtS, x, k(0)) : rewrite(Op::LeS, k(0), x);
    toConst(i, eq ? 0 : 1, IT_W);
    return true;
  }
  if (sw <= W) {
    u32 shift = (u32)__builtin_ctzll(m);
    if (shift > 0 && shift < W) {
      u64 lo = lowMask(shift), top = m | lo;
      u32 bw = 0;
      bool hiOnes = false;
      if (top == wmask) {
        bw = sw > shift + 1 ? sw : shift + 1;
        hiOnes = bw < W;
      } else if (top < wmask && ((top + 1) & top) == 0) {
        bw = (u32)__builtin_ctzll(top + 1);
        if (bw < sw)
          bw = 0;
      }
      if (bw > shift && bw <= W) {
        u64 bmask = lowMask(bw), bm = m & bmask, bc = c & bmask;
        if (hiOnes) {
          u64 hi = wmask & ~bmask;
          u64 expect = (bc & (1ull << (bw - 1))) ? hi : 0;
          if ((c & hi) != expect) {
            toConst(i, eq ? 0 : 1, IT_W);
            return true;
          }
        }
        if (emitSigned(x, bw, shift, bc, eq))
          return true;
        if (bc == 0) {
          u64 lim = 1ull << shift;
          return eq ? rewrite(Op::LtU, x, k((i64)lim)) : rewrite(Op::LtU, k((i64)(lim - 1)), x);
        }
        if (bc == bm) {
          i64 loBound = canonW((i64)(0ull - (1ull << shift)), W);
          return eq ? rewrite(Op::LtU, k((i64)((u64)loBound - 1)), x) : rewrite(Op::LtU, x, k(loBound));
        }
      }
    }
  }
  // x unsigned within uw < W bits
  if (uw < W) {
    u32 shift = (u32)__builtin_ctzll(mw);
    if (shift > 0) {
      u64 lo = lowMask(shift), top = mw | lo;
      u32 bw = 0;
      if (top == ~0ull)
        bw = 64;
      else if (((top + 1) & top) == 0)
        bw = (u32)__builtin_ctzll(top + 1);
      if (bw >= uw && bw > shift && bw < W) {
        bool nat = bw == 8 || bw == 16 || bw == 32;
        u64 sbit = 1ull << (bw - 1), step = 1ull << shift;
        bool load = x->op == Op::Load && !x->sign && x->size * 8u == bw &&
                    (irRealUsers(x, 2) == 1 || (x->lowBits && x->lowBits <= bw));
        // single-bit MSB tests only sign-extend a matching load (which
        // narrowLoads flips to signed); other values stay unsigned
        if (nat && (c == sbit || c == sbit - step) && (shift < bw - 1 || load)) {
          u32 at = 0;
          while (i->bb->insts[at] != i)
            at++;
          Inst* sx = insertAt(i->bb, at, Op::SExt, IT_W, i->loc);
          sx->imm = bw;
          addArg(sx, x);
          return emitSigned(sx, bw, shift, c, eq);
        }
        if (c == 0) {
          u64 lim = 1ull << shift;
          return eq ? rewrite(Op::LtU, x, k((i64)lim)) : rewrite(Op::LtU, k((i64)(lim - 1)), x);
        }
        if (c == mw)
          return eq ? rewrite(Op::LtU, k((i64)(mw - 1)), x) : rewrite(Op::LtU, x, k((i64)mw));
      }
    }
  }
  return false;
}

// Exact divisibility test x % c == 0 / != 0 via modular inverse
// (Granlund and Montgomery, PLDI 1994, sec. 9)
RIVR_NOINLINE bool Opt::foldRemZero(Inst* i) {
  if (expanded || !M->level)
    return false;
  i64 c0 = 0;
  Inst* rem = nullptr;
  if (i->op == Op::CondBr) {
    rem = i->args[0];
  } else if (i->op == Op::Eq || i->op == Op::Ne) {
    Inst *a = i->args[0], *b = i->args[1];
    if (isC(a))
      std::swap(a, b);
    if (!isC(b))
      return false;
    rem = a;
    c0 = b->imm;
  } else {
    return false;
  }
  if (!rem || (rem->op != Op::RemU && rem->op != Op::RemS) || rem->ty != IT_W || !isC(rem->args[1]) ||
      irRealUsers(rem, 2) != 1)
    return false;
  if (i->op != Op::CondBr && i->imm && rem->imm != 32 && M->wordBits != 32)
    return false;
  u32 w = rem->imm == 32 ? 32u : M->wordBits;
  u64 maskW = lowMask(w);
  u64 c = (u64)rem->args[1]->imm & maskW;
  bool sign = rem->op == Op::RemS;
  bool negd = sign && (c >> (w - 1) & 1);
  u64 d = negd ? (0 - c) & maskW : c;
  if (d <= 1)
    return false;
  bool power = !(d & (d - 1));
  // an equal remainder not 0 has the dividend's sign
  if (c0 && (!power || !sign || (c0 < 0 ? 0 - (u64)c0 : (u64)c0) >= d))
    return false;
  if (!power && (M->size >= 2 || !(M->features & FT_MUL)))
    return false;
  u32 at = 0;
  while (i->bb->insts[at] != i)
    at++;
  auto ins = [&](Op op, Inst* x, Inst* y, i64 imm = 0) {
    Inst* r = insertAt(i->bb, at++, op, IT_W, i->loc);
    if (x)
      addArg(r, x);
    if (y)
      addArg(r, y);
    r->imm = imm;
    return r;
  };
  auto kc = [&](u64 v) { return ins(Op::Const, nullptr, nullptr, canonW((i64)v, M->wordBits)); };
  // The low bits test divisibility even for a negative dividend.
  if (power) {
    u64 m = (d - 1) | (c0 ? 1ull << (w - 1) : 0);
    u32 r = i->args[0] != rem;
    setArg(i, r, ins(Op::And, rem->args[0], kc(m)));
    if (c0)
      setArg(i, !r, kc((u64)c0 & m));
    kill(rem);
    return true;
  }
  Inst* x = rem->args[0];
  if (w == 64 && ((M->features & FT_CMP32) || M->abiExt == ABI_EXT_SEXT32) && d <= lowMask(32 - sign) &&
      bounds(x).fits(32, sign)) {
    w = 32;
    maskW = lowMask(w);
  }
  u32 k = (u32)__builtin_ctzll(d);
  u64 dodd = d >> k, inv = 1;
  for (u32 s = 0; s < 6; s++)
    inv *= 2 - dodd * inv;
  inv &= maskW;
  u64 q = sign ? ((1ull << (w - 1)) - 1) / d : maskW / d;
  u64 bound = sign ? 2 * q : q;
  Inst* val = ins(Op::Mul, x, kc(inv));
  if (sign)
    val = ins(Op::Add, val, kc((q << k) & maskW));
  if (k)
    val = ins(Op::RotR, val, kc(k), w);
  u32 cimm = 0;
  if (w == 32 && M->wordBits == 64 && !k) {
    if (M->features & FT_CMP32)
      cimm = 32;
    else
      val = ins(Op::ZExt, val, nullptr, 32);
  }
  Inst* lim = kc(bound);
  if (i->op == Op::CondBr) {
    Inst* cmp = ins(Op::LtU, lim, val, cimm);
    setArg(i, 0, cmp);
  } else {
    bool eq = i->op == Op::Eq;
    i->op = eq ? Op::LeU : Op::LtU;
    i->imm = cimm;
    setArg(i, 0, eq ? val : lim);
    setArg(i, 1, eq ? lim : val);
  }
  kill(rem);
  changed = true;
  return true;
}

// operations the known bits make redundant: masks keeping every possible
// bit, extensions of values that fit, x == 1 and x != 0 of a 0 or 1
RIVR_NOINLINE bool Opt::knownBits(Inst* i) {
  if (i->op == Op::IToF) {
    if (!i->sign && i->args.n == 1 && i->args[0]->ty == IT_W && bounds(i->args[0]).nonNeg(M->wordBits)) {
      i->sign = true;
      changed = true;
      return true;
    }
    return false;
  }
  if (i->ty != IT_W)
    return false;
  switch (i->op) {
  case Op::And:
    for (u32 k = 0; k < 2; k++) {
      Inst* m = i->args[1 - k];
      if (isC(m)) {
        u64 mask = bounds(i->args[k]).uMask();
        if (((u64)m->imm & mask) == mask) {
          replace(i, i->args[k]);
          return true;
        }
      }
    }
    // High-bit masked tag compares: (x & (~0ULL << k)) op tag -> (x >> k) op (tag >> k)
    // across all comparing users (eliminates 64-bit mask & tag constants on all 64-bit ISAs).
    if (M->wordBits == 64 && i->args.n == 2) {
      Inst *x = i->args[0], *km = i->args[1];
      if (isC(x))
        std::swap(x, km);
      if (isC(km) && !isC(x) && km->imm) {
        u64 m = (u64)km->imm;
        u32 k = (u32)__builtin_ctzll(m);
        if (k >= 33 && k <= 63 && m == (~0ull << k)) {
          bool ok = true, anyNonZero = false, anyNeg = false, anySigned = false;
          u32 nReal = 0;
          for (Inst* u : i->users) {
            if (u->dead || u->op == Op::DbgValue)
              continue;
            nReal++;
            if (!isCmp(u->op) || u->imm || u->args.n != 2) {
              ok = false;
              break;
            }
            Inst* c = u->args[0] == i ? u->args[1] : u->args[0];
            if (!isC(c) || ((u64)c->imm & ~m)) {
              ok = false;
              break;
            }
            if (c->imm)
              anyNonZero = true;
            if (c->imm < 0)
              anyNeg = true;
            if (u->op == Op::LtS || u->op == Op::LeS)
              anySigned = true;
          }
          // Multi-user masked tag compares (single-user lets each backend pick its ISA-optimal shift/imm).
          if (ok && nReal >= 2 && anyNonZero) {
            bool arith = anyNeg || anySigned;
            // Drop DbgValue users so -g never observes the shifted value or alters codegen.
            for (u32 q = i->users.n; q-- > 0;) {
              if (q >= i->users.n)
                continue;
              Inst* u = i->users[q];
              if (u->op == Op::DbgValue && !u->dead)
                dropArgs(u);
            }
            i->op = arith ? Op::ShrA : Op::ShrL;
            setArg(i, 0, x);
            setArg(i, 1, entryConst(f, i, (i64)k, IT_W));
            for (Inst* u : i->users) {
              if (u->dead || u->op == Op::DbgValue)
                continue;
              u32 ci = u->args[0] == i ? 1 : 0;
              i64 cv = u->args[ci]->imm;
              i64 nv = arith ? (cv >> k) : (i64)((u64)cv >> k);
              setArg(u, ci, entryConst(f, u, nv, IT_W));
            }
            changed = true;
            return true;
          }
        }
      }
    }
    return false;
  case Op::ZExt:
    if (bounds(i->args[0]).fitsU((u32)i->imm)) {
      replace(i, i->args[0]);
      return true;
    }
    return false;
  case Op::UAddSat:
    if (isK(i->args[1], 0) && bounds(i->args[0]).fitsU((u32)i->imm)) {
      replace(i, i->args[0]);
      return true;
    }
    return false;
  case Op::SExt:
    if (bounds(i->args[0]).fitsS((u32)i->imm)) {
      replace(i, i->args[0]);
      return true;
    }
    return false;
  case Op::DivS:
  case Op::RemS: {
    u32 w = i->imm ? (u32)i->imm : M->wordBits;
    if (bounds(i->args[0]).nonNeg(w) && bounds(i->args[1]).nonNeg(w)) {
      i->op = i->op == Op::DivS ? Op::DivU : Op::RemU;
      changed = true;
      return true;
    }
    return false;
  }
  case Op::ShrA:
    if (bounds(i->args[0]).nonNeg(M->wordBits)) {
      i->op = Op::ShrL;
      changed = true;
      return true;
    }
    return false;
  case Op::Eq:
  case Op::Ne: {
    Inst *a = i->args[0], *b = i->args[1];
    if (isC(a))
      std::swap(a, b);
    if (a->ty == IT_W && isK(b, i->op == Op::Eq ? 1 : 0) && bounds(a).isBool()) {
      replace(i, a);
      return true;
    }
    if (a->ty == IT_W && isC(b)) {
      u32 w = i->imm ? (u32)i->imm : M->wordBits;
      u64 bv = (u64)b->imm & lowMask(w);
      if (bv) {
        u32 wa = width(a);
        if (wa < w && bv > lowMask(wa)) {
          toConst(i, i->op == Op::Ne ? 1 : 0, IT_W);
          return true;
        }
      }
      if (a->op == Op::Select) {
        u64 m = lowMask(w);
        Inst *c = a->args[0], *t = a->args[1], *e = a->args[2];
        bool tc = isC(t), ec = isC(e);
        if (tc && ec) {
          bool tm = (((u64)t->imm & m) == bv) == (i->op == Op::Eq);
          bool em = (((u64)e->imm & m) == bv) == (i->op == Op::Eq);
          if (tm == em) {
            toConst(i, tm ? 1 : 0, IT_W);
            return true;
          }
          if (bounds(c).isBool()) {
            if (tm) {
              replace(i, c);
              return true;
            }
            i->imm = 0;
            return mutate2K(i, Op::Eq, c, 0, IT_W);
          }
        } else if ((tc || ec) && bounds(c).isBool() && irRealUsers(a, 2) == 1) {
          u64 kv = (u64)(tc ? t : e)->imm & m;
          Inst* otherArm = tc ? e : t;
          bool kMatches = (kv == bv) == (i->op == Op::Eq);
          Inst* zero = kMatches != tc ? entryConst(f, i, 0, IT_W) : nullptr;  // may move i in its block
          u32 pos = indexOf(i->bb, i);
          Inst* subCmp = op2(i->op, otherArm, b, i->bb, pos, i->loc);
          subCmp->imm = i->imm;
          Inst* cp = zero ? op2(Op::Eq, c, zero, i->bb, pos, i->loc) : c;
          replace(i, op2(kMatches ? Op::Or : Op::And, cp, subCmp, i->bb, pos, i->loc));
          return true;
        }
      }
      if (a->op == Op::ShrL && isK(b, 0) && isC(a->args[1])) {
        u64 c = (u64)a->args[1]->imm;
        Inst* x = a->args[0];
        if (c > 0 && c < w && (w == M->wordBits || width(x) <= w)) {
          u32 at = 0;
          while (i->bb->insts[at] != i)
            at++;
          Inst* lim = insertAt(i->bb, at, Op::Const, IT_W, i->loc);
          lim->imm = canonW((i64)(1ull << c), w);
          bool eq = i->op == Op::Eq;
          i->op = eq ? Op::LtU : Op::LeU;
          setArg(i, 0, eq ? x : lim);
          setArg(i, 1, eq ? lim : x);
          changed = true;
          return true;
        }
      }
    }
    if (foldRemZero(i))
      return true;
    return foldMaskedCmp(i);
  }
  case Op::LtS:
  case Op::LeS:
  case Op::LtU:
  case Op::LeU: {
    Inst *a = i->args[0], *b = i->args[1];
    if (a->ty != IT_W || isC(a) == isC(b))
      return false;
    u32 w = i->imm ? (u32)i->imm : M->wordBits;
    bool lhsC = isC(a);
    Inst *x = lhsC ? b : a, *k = lhsC ? a : b;
    // IEEE-754: bitcast of an integer-to-float conversion is always finite
    // (f64 <= 0xffefffffffffffff, unsigned <= 0x7fefffffffffffff; f32 <= 0xff7fffff / 0x7f7fffff).
    if ((i->op == Op::LtU || i->op == Op::LeU) && w == M->wordBits && x->op == Op::Bitcast &&
        x->args.n == 1 && x->args[0]->op == Op::IToF) {
      u8 ft = x->args[0]->ty;
      u64 hi = 0;
      if (ft == IT_F64 && w == 64)
        hi = x->args[0]->sign ? 0xffefffffffffffffull : 0x7fefffffffffffffull;
      else if (ft == IT_F32 && w == 32)
        hi = x->args[0]->sign ? 0xff7fffffull : 0x7f7fffffull;
      if (hi) {
        bool lt = i->op == Op::LtU;
        u64 u = (u64)k->imm & lowMask(w);
        if (lhsC ? (lt ? u >= hi : u > hi) : (lt ? u == 0 : false)) {
          toConst(i, 0, IT_W);
          return true;
        }
        if (lhsC ? (!lt && u == 0) : (lt ? u > hi : u >= hi)) {
          toConst(i, 1, IT_W);
          return true;
        }
      }
    }
    u32 wx = width(x);
    if (wx >= w)
      return false;
    u64 hi = lowMask(wx);
    bool lt = i->op == Op::LtS || i->op == Op::LtU;
    if (i->op == Op::LtU || i->op == Op::LeU) {
      u64 u = (u64)k->imm & lowMask(w);
      if (lhsC ? (lt ? u >= hi : u > hi) : (lt ? u == 0 : false)) {
        toConst(i, 0, IT_W);
        return true;
      }
      if (lhsC ? (!lt && u == 0) : (lt ? u > hi : u >= hi)) {
        toConst(i, 1, IT_W);
        return true;
      }
      return false;
    }
    i64 s = canonW(k->imm, w);
    if (lhsC ? (lt ? s >= (i64)hi : s > (i64)hi) : (lt ? s <= 0 : s < 0)) {
      toConst(i, 0, IT_W);
      return true;
    }
    if (lhsC ? (lt ? s < 0 : s <= 0) : (lt ? s > (i64)hi : s >= (i64)hi)) {
      toConst(i, 1, IT_W);
      return true;
    }
    if (s == 0 && (lhsC == lt)) {
      i->op = lhsC ? Op::Ne : Op::Eq;
      changed = true;
      return true;
    }
    return false;
  }
  default: return false;
  }
}

static RIVR_NOINLINE bool isUAddSatComp(Inst* d, Inst* v, u32 w, u32 W, i64 km) {
  if (w == W && d->op == Op::Not && d->args[0] == v)
    return true;
  if (d->op == Op::Xor &&
      ((d->args[0] == v && Opt::isK(d->args[1], km)) || (d->args[1] == v && Opt::isK(d->args[0], km))))
    return true;
  return d->op == Op::Sub && Opt::isK(d->args[0], km) && d->args[1] == v;
}

static RIVR_NOINLINE bool matchUAddSatArm(Opt& o, Inst* c, Inst* sat, Inst* sum, bool onTrue, u32& outW, Inst*& outX,
                                          Inst*& outY) {
  u32 W = o.M->wordBits;
  u64 wmask = lowMask(W);
  if (!Opt::isC(sat))
    return false;
  u64 u = (u64)sat->imm & wmask;
  u32 w = u == 0xff ? 8 : u == 0xffff           ? 16
                      : u == 0xffffffffu        ? 32
                      : (W == 64 && u == ~0ull) ? 64
                                                : 0;
  if (!w || w > W)
    return false;
  u64 m = lowMask(w);
  Inst* add = sum;
  bool wrapped = false;
  if (w < W && ((sum->op == Op::ZExt && sum->imm == w) ||
                (sum->op == Op::And && Opt::isC(sum->args[1]) && ((u64)sum->args[1]->imm & wmask) == m))) {
    add = sum->args[0];
    wrapped = true;
  }
  if (add->op != Op::Add || add->ty != IT_W)
    return false;
  Inst *x = add->args[0], *y = add->args[1];
  if (w < W && (o.width(x) > w || o.width(y) > w))
    return false;
  Inst *a = c->args[0], *b = c->args[1];
  bool ok = false;
  if (!wrapped && w < W && (!c->imm || (c->imm == 32 && w < 32))) {
    bool gt = ((c->op == Op::LtU || c->op == Op::LtS) && b == sum && Opt::isK(a, (i64)m)) ||
              ((c->op == Op::LeU || c->op == Op::LeS) && b == sum && Opt::isK(a, (i64)(m + 1)));
    bool le = ((c->op == Op::LeU || c->op == Op::LeS) && a == sum && Opt::isK(b, (i64)m)) ||
              ((c->op == Op::LtU || c->op == Op::LtS) && a == sum && Opt::isK(b, (i64)(m + 1)));
    ok = onTrue ? gt : le;
  }
  if (!ok && (c->op == Op::LtU || c->op == Op::LeU) &&
      ((w == W && !c->imm) || (wrapped && !c->imm) || (w == 32 && c->imm == 32))) {
    bool ov = c->op == Op::LtU && a == sum && (b == x || b == y);
    bool no = c->op == Op::LeU && b == sum && (a == x || a == y);
    ok = onTrue ? ov : no;
  }
  if (!ok && !wrapped && (c->op == Op::LtU || c->op == Op::LeU) && !c->imm) {
    i64 km = canonW((i64)m, W);
    bool ov = c->op == Op::LtU && ((isUAddSatComp(a, x, w, W, km) && b == y) || (isUAddSatComp(a, y, w, W, km) && b == x));
    bool no = c->op == Op::LeU && ((isUAddSatComp(b, x, w, W, km) && a == y) || (isUAddSatComp(b, y, w, W, km) && a == x));
    ok = onTrue ? ov : no;
  }
  if (!ok)
    return false;
  outW = w;
  outX = x;
  outY = y;
  return true;
}

// unsigned saturating add: select(a + b > M, M, a + b) for a, b fitting in
// w bits (w < W), or select(a + b <u a, M, a + b) / select(M - a <u b, M, a + b)
RIVR_NOINLINE bool Opt::foldUAddSat(Inst* i) {
  if (expanded)
    return false;
  Inst *c = i->args[0], *t = i->args[1], *e = i->args[2];
  if (i->ty != IT_W || !isCmp(c->op))
    return false;
  u32 w = 0;
  Inst *x = nullptr, *y = nullptr;
  if (!matchUAddSatArm(*this, c, t, e, true, w, x, y) && !matchUAddSatArm(*this, c, e, t, false, w, x, y))
    return false;
  dropArgs(i);
  i->op = Op::UAddSat;
  i->imm = w;
  addArg(i, x);
  addArg(i, y);
  changed = true;
  return true;
}

// integer abs, smin, smax, umin, umax from select idioms
RIVR_NOINLINE bool Opt::foldAbsMinMax(Inst* i) {
  if (expanded || i->ty != IT_W)
    return false;
  Inst *c = i->args[0], *t = i->args[1], *e = i->args[2];
  if (!isCmp(c->op) || c->imm)
    return false;
  Inst *a = c->args[0], *b = c->args[1];
  auto toUn = [&](Op op, Inst* x) {
    for (Inst* o : i->args)
      removeUser(o, i);
    i->args.clear();
    i->op = op;
    i->imm = 0;
    addArg(i, x);
    changed = true;
    return true;
  };
  auto toBin = [&](Op op, Inst* x, Inst* y) {
    for (Inst* o : i->args)
      removeUser(o, i);
    i->args.clear();
    i->op = op;
    i->imm = 0;
    addArg(i, x);
    addArg(i, y);
    changed = true;
    return true;
  };
  auto isNegOf = [](Inst* n, Inst* x) {
    return (n->op == Op::Neg && n->args[0] == x) || (n->op == Op::Sub && isK(n->args[0], 0) && n->args[1] == x);
  };
  // abs(x): (x < 0 ? -x : x), (x <= 0 ? -x : x), (0 <= x ? x : -x), (0 < x ? x : -x)
  if (c->op == Op::LtS || c->op == Op::LeS) {
    if (isK(b, 0) && e == a && isNegOf(t, a))
      return toUn(Op::Abs, a);
    if (isK(a, 0) && t == b && isNegOf(e, b))
      return toUn(Op::Abs, b);
  }
  if (c->op == Op::Eq || c->op == Op::Ne)
    return false;
  bool sg = c->op == Op::LtS || c->op == Op::LeS;
  // |a - b|: (a < b ? b - a : a - b), either arm a negation, where the difference fits
  auto isDiff = [&](Inst* d, Inst* x, Inst* y) { return d->op == Op::Sub && d->args[0] == x && d->args[1] == y; };
  if (Inst* d = isDiff(e, a, b) ? e : isDiff(t, b, a) ? t
                                                      : nullptr;
      d && (d == e ? isDiff(t, b, a) || isNegOf(t, e) : isNegOf(e, t)))
    if (ValBounds x = bounds(a), y = bounds(b); x.fitsS(M->wordBits - 1) && y.fitsS(M->wordBits - 1) &&
                                                (sg || (x.nonNeg(M->wordBits) && y.nonNeg(M->wordBits))))
      return toUn(Op::Abs, d);
  if (t == a && e == b)
    return toBin(sg ? Op::SMin : Op::UMin, a, b);
  if (t == b && e == a)
    return toBin(sg ? Op::SMax : Op::UMax, a, b);
  // (x < k ? k : min(x, m)) -> max(min(x, m), k) for k <= m, (m < x ? m : max(x, k)) -> min(max(x, k), m)
  if (c->op == Op::LtS && t == b && isC(b) && e->op == Op::SMin && e->args[0] == a && isC(e->args[1]) && b->imm <= e->args[1]->imm)
    return toBin(Op::SMax, e, t);
  if (c->op == Op::LtS && t == a && isC(a) && e->op == Op::SMax && e->args[0] == b && isC(e->args[1]) && e->args[1]->imm <= a->imm)
    return toBin(Op::SMin, e, t);
  // off-by-one constant boundary: (x < k ? x : k - 1) -> min(x, k - 1), etc.
  u32 W = M->wordBits;
  i64 wmin = W >= 64 ? INT64_MIN : -(1ll << (W - 1));
  i64 wmax = W >= 64 ? INT64_MAX : (1ll << (W - 1)) - 1;
  u64 wmask = lowMask(W);
  auto canDec = [&](i64 k) { return sg ? k > wmin : ((u64)k & wmask) > 0; };
  auto canInc = [&](i64 k) { return sg ? k < wmax : ((u64)k & wmask) < wmask; };
  // through u64: an unsigned bound at the signed limit steps over it
  auto dec = [&](i64 k) { return canonW((i64)((u64)k - 1), W); };
  auto inc = [&](i64 k) { return canonW((i64)((u64)k + 1), W); };
  if ((c->op == Op::LtS || c->op == Op::LtU) && isC(b) && canDec(b->imm) && t == a && isK(e, dec(b->imm)))
    return toBin(sg ? Op::SMin : Op::UMin, a, e);
  if ((c->op == Op::LeS || c->op == Op::LeU) && isC(a) && canDec(a->imm) && e == b && isK(t, dec(a->imm)))
    return toBin(sg ? Op::SMin : Op::UMin, b, t);
  if ((c->op == Op::LtS || c->op == Op::LtU) && isC(a) && canInc(a->imm) && t == b && isK(e, inc(a->imm)))
    return toBin(sg ? Op::SMax : Op::UMax, b, e);
  if ((c->op == Op::LeS || c->op == Op::LeU) && isC(b) && canInc(b->imm) && e == a && isK(t, inc(b->imm)))
    return toBin(sg ? Op::SMax : Op::UMax, a, t);
  return false;
}

// x clamped to k bits by its sign: M <u x ? ~x >> 31 : x with M = 2^k - 1,
// the shift masked by M or only k bits of the result used, is min(max(x, 0),
// M); M <u x + H ? x >> 31 ^ (H - 1) : x with M = 2 H - 1 is min(max(x, -H), H - 1)
RIVR_NOINLINE bool Opt::foldClamp(Inst* i) {
  Inst *c = i->args[0], *t = i->args[1], *e = i->args[2];
  if (expanded || i->ty != IT_W || c->op != Op::LtU || !isC(c->args[0]))
    return false;
  Inst* y = c->args[1];
  u32 bits = c->imm ? (u32)c->imm : M->wordBits;
  if (y->op == Op::ZExt && y->imm < (i64)bits) {
    bits = (u32)y->imm;
    y = y->args[0];
  }
  u64 m = (u64)c->args[0]->imm;
  if (!m || m & (m + 1) || m >> (bits - 1))
    return false;
  u32 k = (u32)__builtin_popcountll(m);
  bool low = true;  // the users take k bits only
  for (Inst* u : i->users)
    low &= u->op == Op::DbgValue || ((u->op == Op::ZExt || u->op == Op::SExt) && u->imm <= (i64)k) ||
           (u->op == Op::And && isC(u->args[1]) && !((u64)u->args[1]->imm & ~m)) ||
           (u->op == Op::Store && u->size * 8u <= k && u->args[0] != i);
  i64 lo = 0, hi = (i64)m;
  Inst* s = t;
  if (t->op == Op::Xor && isK(t->args[1], hi >> 1) && y->op == Op::Add && isK(y->args[1], (hi >> 1) + 1)) {
    y = y->args[0], s = t->args[0];
    hi >>= 1;
    lo = -hi - 1;
  } else if (t->op == Op::And && isK(t->args[1], hi))
    s = t->args[0];
  else if (!low)
    return false;
  if (s->op != Op::ShrA || !isC(s->args[1]) || (u64)s->args[1]->imm >= M->wordBits)
    return false;
  Inst* z = s->args[0];
  if (!lo) {
    if (z->op != Op::Not)
      return false;
    z = z->args[0];
  }
  // the compare sees all of x, the shift only the sign of z: x or shifted right to x
  auto full = [&](Inst* v) { return v->op == Op::SExt && v->imm == (i64)bits ? v->args[0] : v; };
  Inst* x = full(z) == full(y) ? z : y;
  if (bounds(x).s > bits || bounds(z).s > s->args[1]->imm + 1 ||
      (x != z && !(x->op == Op::ShrA && isC(x->args[1]) && x->args[0] == z)))
    return false;
  // e is x where the compare is false
  bool ext = (e->op == Op::SExt && e->imm > (i64)k - (lo != 0)) || (e->op == Op::ZExt && !lo && e->imm >= (i64)k);
  if (e != x && !(low && full(e) == full(x)) && !(ext && e->imm <= (i64)bits && full(e->args[0]) == full(x)))
    return false;
  Inst *kl = constBefore(i, lo, IT_W), *kh = constBefore(i, hi, IT_W);
  u32 at = indexOf(i->bb, i);
  Inst* v = op2(Op::SMax, x, kl, i->bb, at, i->loc);
  replace(i, op2(Op::SMin, v, kh, i->bb, at, i->loc));
  return true;
}

// Writing bit k of x with its old value XOR a boolean toggles just that bit.
bool Opt::foldBitToggle(Inst* i) {
  Inst* c = i->args[0];
  if (i->ty != IT_W || (c->op != Op::Ne && c->op != Op::Eq && c->op != Op::Xor))
    return false;
  Inst *set = i->args[c->op == Op::Eq ? 2 : 1], *clear = i->args[c->op == Op::Eq ? 1 : 2];
  if (set->op != Op::Or || clear->op != Op::And)
    return false;
  auto other = [](Inst* op, Inst* x) {
    return op->args[0] == x ? op->args[1] : op->args[1] == x ? op->args[0]
                                                             : nullptr;
  };
  for (u32 j = 0; j < 2; j++) {
    Inst *bit = c->args[j], *toggle = c->args[1 - j];
    if (bit->op != Op::And || bit->ty != IT_W || !isK(bit->args[1], 1))
      continue;
    Inst* shift = bit->args[0];
    if (shift->op != Op::ShrL && shift->op != Op::ShrA)
      continue;
    Inst *x = shift->args[0], *k = shift->args[1], *mask = other(set, x), *inv = other(clear, x);
    if (!mask || mask->op != Op::Shl || !isK(mask->args[0], 1) || mask->args[1] != k || !inv)
      continue;
    // A narrow complement suffices when it covers every possible set bit of x.
    Inst* ones = inv->op == Op::Xor ? other(inv, mask) : nullptr;
    if (!(inv->op == Op::Not && inv->args[0] == mask) &&
        !(ones && isC(ones) && !(bounds(x).uMask() & ~(u64)ones->imm)))
      continue;
    if (!bounds(toggle).isBool())
      continue;
    u32 pos = indexOf(i->bb, i);
    Inst* delta = op2(Op::Shl, toggle, k, i->bb, pos, i->loc);
    replace(i, op2(Op::Xor, x, delta, i->bb, pos, i->loc));
    return true;
  }
  return false;
}

// Under each arm, a select of the same condition is known. Look through
// single-use shifts so the two paths can shift independently by constants.
static Inst* selectPred(Inst* c, u32& k) {
  if ((c->op == Op::Eq || c->op == Op::Ne) && !c->imm && Opt::isK(c->args[1], 0)) {
    if (c->op == Op::Eq)
      k = 3 - k;
    return c->args[0];
  }
  return c;
}

RIVR_NOINLINE static Inst* selectArm(Inst* c, u32 which, Inst* v) {
  u32 j = which;
  return v->op == Op::Select && selectPred(v->args[0], j) == c ? v->args[j] : v;
}

bool Opt::foldSelectArms(Inst* i) {
  for (u32 k = 1; k < i->args.n; k++) {
    u32 which = k;
    Inst* c = selectPred(i->args[0], which);
    Inst* v = i->args[k];
    if (Inst* known = selectArm(c, which, v); known != v) {
      setArg(i, k, known);
      changed = true;
      return true;
    }
    if ((v->op != Op::Shl && v->op != Op::ShrL && v->op != Op::ShrA) || v->bb != i->bb || irRealUsers(v, 2) != 1)
      continue;
    Inst *x = selectArm(c, which, v->args[0]), *n = v->args[1], *count = selectArm(c, which, n);
    if (x == v->args[0] && x->bb == i->bb && (x->op == Op::And || x->op == Op::Or || x->op == Op::Xor) && irRealUsers(x, 2) == 1) {
      Inst *a = selectArm(c, which, x->args[0]), *b = selectArm(c, which, x->args[1]);
      if (a != x->args[0] || b != x->args[1])
        x = insertAt(i->bb, indexOf(i->bb, i), x->op, x->ty, x->loc, a, b);
    }
    if (n->op == Op::Neg) {
      Inst* a = selectArm(c, which, n->args[0]);
      i64 r;
      if (a != n->args[0] && isC(a) && foldUnary(n->op, n->ty, a->ty, a->imm, n->imm, n->sign, M->wordBits, r))
        count = entryConst(f, i, r, n->ty);
    }
    if (x != v->args[0] || count != n) {
      Inst* shift = insertAt(i->bb, indexOf(i->bb, i), v->op, v->ty, v->loc, x, count);
      shift->imm = v->imm;
      setArg(i, k, shift);
      changed = true;
      return true;
    }
  }
  return false;
}

RIVR_NOINLINE bool Opt::mutate1(Inst* i, Op op, Inst* a) {
  i->op = op;
  i->zeroAbove = i->signBits = 0;
  i->aux = 0;
  i->ptr = false;
  if (i->args[0] != a)
    setArg(i, 0, a);
  readArg(i, 0);
  changed = true;
  return true;
}

RIVR_NOINLINE bool Opt::mutate2(Inst* i, Op op, Inst* a, Inst* b) {
  i->op = op;
  i->zeroAbove = i->signBits = 0;
  i->aux = 0;
  i->ptr = false;
  if (i->args[0] != a)
    setArg(i, 0, a);
  if (i->args[1] != b)
    setArg(i, 1, b);
  readArg(i, 0);
  readArg(i, 1);
  changed = true;
  return true;
}

RIVR_NOINLINE bool Opt::mutate2K(Inst* i, Op op, Inst* a, i64 k, u8 ty) {
  return mutate2(i, op, a, entryConst(f, i, k, ty));
}

RIVR_NOINLINE bool Opt::toUnary(Inst* i, Op op, Inst* a) {
  i->op = op;
  i->zeroAbove = i->signBits = 0;
  i->aux = 0;
  i->ptr = false;
  for (u32 k = i->args.n; k-- > 1;) {
    removeUser(i->args[k], i);
    i->args.pop();
  }
  if (i->args[0] != a)
    setArg(i, 0, a);
  readArg(i, 0);
  changed = true;
  return true;
}

RIVR_NOINLINE bool Opt::simplifySelect(Inst* i) {
  Inst* c = i->args[0];
  if (isC(c)) {
    replace(i, i->args[c->imm ? 1 : 2]);
    return true;
  }
  if (i->args[1] == i->args[2]) {
    replace(i, i->args[1]);
    return true;
  }
  if (c->op == Op::Xor && isK(c->args[1], 1) && bounds(c->args[0]).isBool()) {
    Inst *a1 = i->args[1], *a2 = i->args[2];
    setArg(i, 0, c->args[0]);
    setArg(i, 1, a2);
    setArg(i, 2, a1);
    changed = true;
    return true;
  }
  if (i->ty == IT_W && foldSelectArms(i))
    return true;
  // an arm that is the 0 or 1 condition itself
  for (u32 k = 1; k <= 2; k++)
    if (i->args[k] == c && c->ty == IT_W && bounds(c).isBool()) {
      setArg(i, k, entryConst(f, i, k == 1, IT_W));
      changed = true;
      return true;
    }
  // of 1 and 0 on a 0 or 1 condition: the condition, or its inverse
  if (i->ty == IT_W && c->ty == IT_W && bounds(c).isBool()) {
    if (isK(i->args[1], 1) && isK(i->args[2], 0)) {
      replace(i, c);
      return true;
    }
    if (isK(i->args[1], 0) && isK(i->args[2], 1) && (isCmp(c->op) || isFCmp(c->op)) && irRealUsers(c, 2) == 1 && invert(c)) {
      for (u32 k = c->users.n; k-- > 0;)
        if (c->users[k]->op == Op::DbgValue)
          dropArgs(c->users[k]);
      replace(i, c);
      return true;
    }
  }
  if (foldUAddSat(i) || foldAbsMinMax(i) || foldClamp(i) || foldBitToggle(i) || joinTests(i))
    return true;
  // select(c, ext_b(u), ext_b(v)) -> ext_b(select(c, u, v))
  if (i->ty == IT_W) {
    Inst *x = i->args[1], *y = i->args[2];
    auto isExt = [](Inst* e) { return e->op == Op::SExt || e->op == Op::ZExt; };
    Op eop = isExt(x) ? x->op : isExt(y) ? y->op
                                         : Op::Const;
    i64 eb = isExt(x) ? x->imm : isExt(y) ? y->imm
                                          : 0;
    auto fitsExt = [&](Inst* v) {
      return (v->op == eop && v->imm == eb) ||
             (isC(v) && extConst(v->imm, (u32)eb, eop == Op::SExt) == v->imm);
    };
    if (eop != Op::Const && fitsExt(x) && fitsExt(y) &&
        ((isExt(x) && irRealUsers(x, 2) == 1) || (isExt(y) && irRealUsers(y, 2) == 1))) {
      Inst *ux = isExt(x) ? x->args[0] : x, *uy = isExt(y) ? y->args[0] : y;
      if (ux->ty == IT_W && uy->ty == IT_W) {
        u32 pos = 0;
        while (i->bb->insts[pos] != i)
          pos++;
        Inst* s = insertAt(i->bb, pos, Op::Select, IT_W, i->loc, c, ux, uy);
        i->imm = eb;
        return toUnary(i, eop, s);
      }
    }
  }
  return false;
}

// ext32(select(x <u K, v, y)) of x = ext32(v), K and y below 2^31: select(x <u K, x, y)
RIVR_NOINLINE bool Opt::chosenExtended(Inst* i) {
  Inst *s = i->args[0], *c = s->args[0], *arm[3] = {c, s->args[1], s->args[2]};
  bool any = false;
  for (u32 k = 1; k <= 2; k++) {
    if (bounds(arm[k]).fitsU(31))
      continue;
    if (chosenBits(s, k, 32) > 31)
      return false;
    arm[k] = c->args[k - 1];
    if (arm[k]->op != Op::SExt && arm[k]->op != Op::ZExt)
      return false;
    any = true;
  }
  if (!any)
    return false;
  replace(i, insertAt(i->bb, indexOf(i->bb, i), Op::Select, IT_W, i->loc, arm[0], arm[1], arm[2]));
  return true;
}

RIVR_NOINLINE bool Opt::simplifyPhi(Inst* i) {
  Inst* same = nullptr;
  bool copies = false, allSame = true;
  for (Inst* a : i->args) {
    if (a == i || a == same)
      continue;
    if (same && !(isC(a) && isC(same) && a->ty == same->ty && a->imm == same->imm)) {
      allSame = false;
      break;
    }
    copies |= same != nullptr;
    same = a;
  }
  // equal constants of several blocks: one in the phi's block
  if (allSame && same) {
    if (copies) {
      u32 k = 0;
      while (i->bb->insts[k]->op == Op::Phi)
        k++;
      same = entryConst(f, i->bb->insts[k], same->imm, same->ty);
    }
    replace(i, same);
    return true;
  }
  // A branch can fix its condition's value on the edge into this phi.
  if (i->ty == IT_W) {
    bool folded = false;
    for (u32 k = 0; k < i->args.n; k++) {
      i64 v;
      bool exact;
      if (!isC(i->args[k]) && edgeValue(i->bb, k, i, v, exact, 0) && exact) {
        setArg(i, k, kBefore(i->bb->preds[k], v));
        folded = true;
      }
    }
    if (folded) {
      changed = true;
      return true;
    }
  }
  if (isVecTy(i->ty) && i->args.n >= 2) {
    // Merge the bytes before testing their signs, so VFirst can use the
    // same sign bits as the VAll tests on the incoming paths.
    Inst* lhs = i->args[0]->op == Op::LtS ? i->args[0]->args[0] : nullptr;
    Inst* use = lhs ? irSoleUser(i) : nullptr;
    bool signs = use && use->op == Op::VFirst && M->vec.bytes && i->ty == IT_V8 &&
                 lhs->op == Op::VSplat && lhs->bb != i->bb && isK(lhs->args[0], -1);
    bool allNot = true;
    for (Inst* a : i->args) {
      allNot &= a->op == Op::Not && a->bb != i->bb && a->args[0]->ty == i->ty;
      signs &= a->op == Op::LtS && a->bb != i->bb && a->args[0] == lhs;
    }
    if (allNot || signs) {
      Inst* np = insertAt(i->bb, 0, Op::Phi, i->ty, i->loc);
      for (Inst* a : i->args)
        addArg(np, a->args[signs ? 1 : 0]);
      u32 k = 0;
      while (i->bb->insts[k]->op == Op::Phi)
        k++;
      Inst* nn = signs ? insertAt(i->bb, k, Op::LtS, i->ty, i->loc, lhs, np)
                       : insertAt(i->bb, k, Op::Not, i->ty, i->loc, np);
      replace(i, nn);
      return true;
    }
  }
  // Phi(Add(inv, x1), Add(inv, x2), ...) -> Add(inv, p) when p = Phi(x1, x2, ...) exists in i->bb
  if (i->ty == IT_W && i->args.n >= 2 && i->args[0]->op == Op::Add && i->args[0]->ty == IT_W) {
    for (u32 side = 0; side < 2; side++) {
      Inst* inv = i->args[0]->args[side];
      if (inv->bb == i->bb)
        continue;
      bool ok = true;
      for (Inst* a : i->args)
        if (a->op != Op::Add || a->ty != IT_W || (a->args[0] != inv && a->args[1] != inv)) {
          ok = false;
          break;
        }
      if (!ok)
        continue;
      for (Inst* p : i->bb->insts) {
        if (p->op != Op::Phi)
          break;
        if (p == i || p->dead || p->ty != IT_W || p->args.n != i->args.n)
          continue;
        bool match = true;
        for (u32 j = 0; j < i->args.n; j++) {
          Inst* a = i->args[j];
          Inst* x = a->args[0] == inv ? a->args[1] : a->args[0];
          if (p->args[j] != x) {
            match = false;
            break;
          }
        }
        if (match) {
          u32 k = 0;
          while (i->bb->insts[k]->op == Op::Phi)
            k++;
          Inst* add = insertAt(i->bb, k, Op::Add, IT_W, i->loc, inv, p);
          replace(i, add);
          return true;
        }
      }
    }
  }
  return false;
}

// 0 shifted is 0, and -1 stays -1 where the sign comes in
bool Opt::sameShifted(Inst* i) {
  Inst* x = i->args[0];
  if (!isC(x) || x->ty != i->ty || (x->imm && !(i->op == Op::ShrA && x->imm == -1)))
    return false;
  replace(i, x);
  return true;
}

// a shift by W - n, or W - m - n, is one by -n, or -(m + n): counts are
// modulo W, a mask of them too (late: W - n tells rotates that n is not 0)
RIVR_NOINLINE bool Opt::negCount(Inst* i) {
  Inst* d = i->args[1];
  u32 W = M->wordBits;
  while ((((d->op == Op::ZExt || d->op == Op::SExt) && d->imm >= 8) ||
          (d->op == Op::And && isC(d->args[1]) && !(~d->args[1]->imm & (W - 1)))) &&
         irRealUsers(d, 2) == 1)
    d = d->args[0];
  if (!expanded || i->ty != IT_W || d->op != Op::Sub || d->ty != IT_W || irRealUsers(d, 2) != 1 || bounds(d).uMask() < W)
    return false;
  auto multiple = [&](Inst* x) { return isC(x) && x->imm && !(x->imm & (W - 1)); };
  Inst *m = d->args[0], *n = d->args[1];
  if (m->op == Op::Sub && m->ty == IT_W && multiple(m->args[0]) && irRealUsers(m, 2) == 1)
    n = insertAt(i->bb, indexOf(i->bb, i), Op::Add, IT_W, i->loc, m->args[1], n);
  else if (!multiple(m))
    return false;
  return mutate2(i, i->op, i->args[0], insertAt(i->bb, indexOf(i->bb, i), Op::Neg, IT_W, i->loc, n));
}

// (x & 1 << n) != 0 -> (x >> n) & 1 where the compare is a value, no
// condition a branch or select tests, and only it reads 1 << n
RIVR_NOINLINE bool Opt::bitValue(Inst* i) {
  Inst* a = i->args[0];
  if (!expanded || i->op != Op::Ne || a->op != Op::And || a->ty != IT_W || irRealUsers(a, 2) != 1)
    return false;
  auto tests = [](auto&& self, Inst* v, u32 depth) -> bool {
    for (Inst* u : v->users)
      if (!u->dead && (u->op == Op::CondBr || (u->op == Op::Select && u->args[0] == v) ||
                       (depth && (u->op == Op::And || u->op == Op::Or || u->op == Op::Xor || u->op == Op::Eq || u->op == Op::Ne) && self(self, u, depth - 1))))
        return true;
    return false;
  };
  if (tests(tests, i, 2))
    return false;
  u32 w = i->imm ? (u32)i->imm : M->wordBits;
  for (u32 j = 0; j < 2; j++) {
    Inst *x = a->args[j], *b = a->args[1 - j], *n = nullptr;
    if (isC(b) && isPow2((u64)b->imm & lowMask(w)))
      return mutate2K(i, Op::And, opBefore(i, Op::ShrL, x, wordBefore(i, log2u((u64)b->imm & lowMask(w)))), 1);
    // a bit number below w, or x without bits above the shift's extension
    u32 zw = b->op == Op::ZExt ? (u32)b->imm : M->wordBits;
    Inst* s = b->op == Op::ZExt && irRealUsers(b, 2) == 1 ? b->args[0] : b;
    if (s->op == Op::Shl && s->ty == IT_W && isK(s->args[0], 1) && !isC(s->args[1]) && s->bb == i->bb && irRealUsers(s, 2) == 1)
      n = s->args[1];
    if (n && (bounds(n).uMask() < std::min(w, zw) || (w == M->wordBits && !(bounds(x).uMask() & ~lowMask(zw)))))
      return mutate2K(i, Op::And, opBefore(i, Op::ShrL, x, n), 1);
  }
  return false;
}

// (x & y) ^ (~x & z) -> ((y ^ z) & x) ^ z (also of an or): one operation
// less where no instruction ands a complement
RIVR_NOINLINE bool Opt::choose(Inst* i) {
  if (!expanded || (M->features & FT_ANDN))
    return false;
  auto only = [](Inst* x, Op op) { return x->op == op && x->ty == IT_W && irRealUsers(x, 2) == 1; };
  for (u32 k = 0; k < 2; k++) {
    Inst *p = i->args[k], *q = i->args[1 - k];
    if (p == q || !only(p, Op::And) || !only(q, Op::And))
      continue;
    for (u32 j = 0; j < 4; j++) {
      Inst *x = p->args[j & 1], *y = p->args[~j & 1], *n = q->args[j >> 1], *z = q->args[~j >> 1 & 1];
      if (!only(n, Op::Not) || n->args[0] != x || isC(y) || isC(z))
        continue;
      u32 at = indexOf(i->bb, i);
      Inst* t = insertAt(i->bb, at, Op::Xor, IT_W, i->loc, y, z);
      Inst* u = insertAt(i->bb, at + 1, Op::And, IT_W, i->loc, t, x);
      return mutate2(i, Op::Xor, u, z);
    }
  }
  return false;
}

// the low bits of v that its users read
RIVR_NOINLINE u32 Opt::demand(Inst* v) {
  if (v->lowBits)
    return v->lowBits;
  u32 n = 0;
  for (Inst* u : v->users)
    for (u32 k = 0; k < u->args.n && !u->dead && u->op != Op::DbgValue; k++)
      if (u->args[k] == v)
        n = std::max(n, needs(u, k, M->wordBits));
  return n;
}

// v gets users that read its low n bits: more of its operands' bits are read then as well
RIVR_NOINLINE void Opt::readMore(Inst* v, u32 n) {
  if (!v->lowBits || v->lowBits >= n)
    return;
  Vec<Pair<Inst*, u32>> todo;
  todo.push(makePair(v, n));
  while (todo.n) {
    Inst* x = todo.back().first;
    u32 b = todo.back().second;
    todo.pop();
    if (!x->lowBits || x->lowBits >= b)
      continue;
    x->lowBits = b < M->wordBits ? (u8)b : (u8)0;
    for (u32 k = 0; k < x->args.n; k++)
      todo.push(makePair(x->args[k], needs(x, k, b)));
  }
}

// i reads its operand k since narrow(): as many bits as i's users where the
// operation passes them on, else a word (a width in imm or size, or a second
// operand may come later)
RIVR_NOINLINE void Opt::readArg(Inst* i, u32 k) {
  if (!i->args[k]->lowBits || i->op == Op::DbgValue)
    return;
  bool passes = false;
  switch (i->op) {
  case Op::Add:
  case Op::Sub:
  case Op::Mul:
  case Op::Or:
  case Op::Xor:
  case Op::Not:
  case Op::Neg:
  case Op::Phi:
  case Op::Select: passes = true; break;
  case Op::And:
  case Op::Shl:
  case Op::ShrL:
  case Op::ShrA: passes = i->args.n == 2; break;
  default: break;
  }
  u32 W = M->wordBits;
  readMore(i->args[k], passes ? needs(i, k, i->lowBits ? i->lowBits : W) : W);
}

// after a pass that adds users by itself, until the next narrow()
void Opt::forgetDemand() {
  for (Block* b : f->blocks)
    for (Inst* i : b->insts)
      i->lowBits = 0;
}

// The bytes of x by their origin, through an or tree (no deeper than a word
// has bytes) and operations that move whole bytes; of an or of two values the
// one that alone reaches the wanted bytes (a mask).
RIVR_NOINLINE Opt::ByteMap Opt::bytesOf(Inst* x, u32 depth, u32 want, u32 steps) {
  u32 W = M->wordBits, nb = W / 8;
  ByteMap r, p;
  Inst* c = x->args.n > 1 ? x->args[1] : nullptr;
  i64 k = c && isC(c) ? c->imm : x->imm;
  auto from = [&](u32 j, u32 at) { r.from[j] = at < nb ? p.from[at] : (u8)BYTE_ZERO; };
  bool shift = c && isC(c) && k > 0 && k < W && !(k % 8);
  u32 n = (u32)k / 8;
  if (x->op == Op::Or && depth && steps && x->ty == IT_W) {
    p = bytesOf(x->args[0], depth - 1, want, steps - 1);
    ByteMap q = p.v ? bytesOf(c, depth - 1, want, steps - 1) : ByteMap();
    if (!p.v || !q.v)
      return ByteMap();
    if (p.v != q.v) {
      bool pz = true, qz = true;
      for (u32 j = 0; j < nb; j++) {
        pz &= !(want >> j & 1) || p.from[j] == BYTE_ZERO;
        qz &= !(want >> j & 1) || q.from[j] == BYTE_ZERO;
      }
      if (!pz && !qz)
        return ByteMap();
      r = qz ? p : q;
      for (u32 j = 0; j < nb; j++)
        if (!(want >> j & 1))
          r.from[j] = BYTE_ANY;
      return r;
    }
    r.v = p.v;
    for (u32 j = 0; j < nb; j++)
      r.from[j] = p.from[j] == BYTE_ZERO || p.from[j] == q.from[j] ? q.from[j] : q.from[j] == BYTE_ZERO ? p.from[j]
                                                                                                        : (u8)BYTE_ANY;
    return r;
  }
  bool ext = (x->op == Op::ZExt || x->op == Op::SExt || x->op == Op::Bswap) && !(k % 8);
  bool rot = x->op == Op::RotL || x->op == Op::RotR;
  u32 rb = rot ? (u32)x->imm / 8 : 0;
  bool moves = (x->op == Op::And && c && isC(c)) || ext || ((x->op == Op::Shl || x->op == Op::ShrL || x->op == Op::ShrA || rot) && shift);
  Inst* a = moves && x->ty == IT_W ? x->args[0] : nullptr;
  if (a && a->ty == IT_W && steps) {
    // the operand's bytes that reach the wanted ones (all where that is not followed)
    u32 all = (u32)lowMask(nb), w = all;
    if (x->op == Op::And || x->op == Op::ZExt)
      w = want;
    else if (x->op == Op::Shl)
      w = want >> n;
    else if (x->op == Op::ShrL)
      w = want << n;
    p = bytesOf(a, depth, w & all, steps - 1);
  }
  if (!p.v) {
    u64 zero = knownZeroBits(x, W);
    r.v = x;
    for (u32 j = 0; j < nb; j++)
      r.from[j] = (zero >> 8 * j & 0xff) == 0xff ? (u8)BYTE_ZERO : (u8)j;
    return r;
  }
  r.v = p.v;
  for (u32 j = 0; j < nb; j++)
    switch (x->op) {
    case Op::And: {
      u32 m = (u64)k >> 8 * j & 0xff;
      r.from[j] = !m || p.from[j] == BYTE_ZERO ? (u8)BYTE_ZERO : m == 0xff ? p.from[j]
                                                                           : (u8)BYTE_ANY;
      break;
    }
    case Op::Shl: from(j, j - n); break;
    case Op::ShrL: from(j, j + n); break;
    case Op::Bswap: from(j, n - 1 - j); break;
    case Op::RotL: from(j, j < rb ? (j + rb - n % rb) % rb : nb); break;
    case Op::RotR: from(j, j < rb ? (j + n) % rb : nb); break;
    default:  // ShrA, SExt and ZExt
      from(j, x->op == Op::ShrA ? j + n : j);
      if (x->op == Op::ShrA ? j + n >= nb : j >= n)
        r.from[j] = x->op == Op::ZExt ? (u8)BYTE_ZERO : (u8)BYTE_ANY;
    }
  return r;
}

// A store of fewer bytes than a word takes them from where they come from:
// v >> 8 * s instead of a longer chain of shifts and ors (of two words' bytes)
RIVR_NOINLINE bool Opt::storedBytes(Inst* st) {
  u32 W = M->wordBits, nb = W / 8, d = st->size;
  Inst* x = st->args[1];
  // a float's representation from its own register (keep local slots uniform for promote)
  if (Inst* v = x->op == Op::Bitcast ? x->args[0] : nullptr;
      v && !st->vol && !st->aux && st->args[0]->op != Op::Slot &&
      ((v->ty == IT_F64 && d == 8) || (v->ty == IT_F32 && d == 4))) {
    setArg(st, 1, v);
    return true;
  }
  if (x->ty != IT_W || d >= nb || (x->op != Op::ShrL && x->op != Op::Or))
    return false;
  ByteMap t = bytesOf(x, nb - 1, (u32)lowMask(d));
  u32 s = t.v ? t.from[0] : nb;
  for (u32 j = 0; j < d && s < nb; j++)
    s = t.from[j] == s + j ? s : nb;
  if (s >= nb || t.v == x || (x->op == Op::ShrL && x->args[0] == t.v))
    return false;
  Inst* v = t.v;
  if (s) {
    Inst* c = entryConst(f, st, s * 8, IT_W);
    v = insertAt(st->bb, indexOf(st->bb, st), Op::ShrL, IT_W, st->loc, v, c);
  }
  setArg(st, 1, v);
  return true;
}

// x keeps only the bits its users read: the bounds of it and of what is
// computed from its other bits no longer hold.
RIVR_NOINLINE void Opt::forgetBounds(Inst* x) {
  if (f->dbgVars.n) {
    Vec<u8> seen;
    dropMarkers(f, x, demand(x), seen);
  }
  Vec<Inst*> work;
  ValBounds top{(u8)M->wordBits, (u8)M->wordBits};
  auto forget = [&](Inst* i) {
    if (i->id < btab.n && btab[i->id].gen == bGen && !(btab[i->id].b == top)) {
      btab[i->id].b = top;
      work.push(i);
    }
  };
  forget(x);
  while (work.n) {
    Inst* i = work.back();
    work.pop();
    for (Inst* u : i->users)
      if (!u->dead && u->ty == IT_W && u->op != Op::ZExt && u->op != Op::SExt)
        forget(u);
  }
}

// An or of one value's bytes that puts them back in order or in reverse is
// that value, shifted and extended, or its byte swap.
RIVR_NOINLINE bool Opt::byteTree(Inst* i) {
  u32 W = M->wordBits, nb = W / 8;
  Inst* u = irSoleUser(i);
  if (u && u->op == Op::Or)
    return false;
  ByteMap t = bytesOf(i, nb - 1);
  if (!t.v || t.v == i)
    return false;
  u32 d = (demand(i) + 7) / 8;
  if (!d)
    return false;
  u64 zero = knownZeroBits(t.v, W);
  bool clear = true;  // the bytes nobody reads are zero
  for (u32 j = d; j < nb; j++)
    clear &= t.from[j] == BYTE_ZERO;
  // byte j of the result is byte e of v
  auto is = [&](u32 j, u32 e) { return t.from[j] == e || (t.from[j] == BYTE_ZERO && (zero >> 8 * e & 0xff) == 0xff); };
  for (u32 n = 2; n <= nb && d > 1; n *= 2) {
    bool ok = true;
    for (u32 j = 0; ok && j < d; j++)
      ok = j < n ? is(j, n - 1 - j) : t.from[j] == BYTE_ZERO;
    if (ok) {
      if (d < nb && !(clear && n <= d))
        forgetBounds(i);
      i->imm = n * 8;
      return toUnary(i, Op::Bswap, t.v);
    }
  }
  u32 s = t.from[0], n = 0;
  if (s >= nb)
    return false;
  while (n < d && s + n < nb && is(n, s + n))
    n++;
  bool above = n < d;
  for (u32 j = n; j < d; j++)
    if (t.from[j] != BYTE_ZERO)
      return false;
  if (above && !isPow2(n))
    return false;
  if (d < nb && !(above && clear))
    forgetBounds(i);
  Inst* v = t.v;
  if (s) {
    if (!above)
      return mutate2K(i, Op::ShrL, v, s * 8);
    Inst* c = entryConst(f, i, s * 8, IT_W);  // may move i
    v = insertAt(i->bb, indexOf(i->bb, i), Op::ShrL, IT_W, i->loc, v, c);
  }
  if (above) {
    i->imm = n * 8;
    return toUnary(i, Op::ZExt, v);
  }
  replace(i, v);
  return true;
}

// (x << c) | (x >>u d) with c + d a multiple of w -> a rotate of w bits by the
// count that is not the difference
RIVR_NOINLINE bool Opt::rotation(Inst* i) {
  u32 W = M->wordBits;
  auto low = [&](Inst* v, u32 w) {
    if ((v->op == Op::ZExt && v->imm == w) || (v->op == Op::And && isC(v->args[1]) && (u64)v->args[1]->imm == lowMask(w)))
      return v->args[0];
    return v;
  };
  for (u32 side = 0; side < 2; side++)
    for (u32 w = W; w >= 32; w /= 2) {
      Inst *l = i->args[side], *r = i->args[1 - side], *l0 = l;
      if (w < W)
        l = low(l, w);
      if (l->op != Op::Shl || l->ty != IT_W || r->op != Op::ShrL || r->ty != IT_W)
        continue;
      Inst *c = l->args[1], *d = r->args[1], *x = l->args[0];
      i32 way = 1;
      if (isC(c) && isC(d)) {
        if (c->imm <= 0 || d->imm <= 0 || (u64)c->imm + (u64)d->imm != w)
          continue;
      } else {
        // narrower than the word: both counts below w, or exactly n and w - n
        bool exact;
        way = oppositeCounts(c, d, w, exact);
        if (!way || (w < W && !exact && (bounds(c).uMask() >= w || bounds(d).uMask() >= w)))
          continue;
      }
      if (w == W ? x != r->args[0] : width(r->args[0]) > w || low(x, w) != low(r->args[0], w) || (l == l0 && demand(i) > w))
        continue;
      if (w < W && l == l0)
        forgetBounds(i);
      i->imm = w;
      return mutate2(i, way > 0 ? Op::RotL : Op::RotR, w < W ? low(x, w) : x, way > 0 ? c : d);
    }
  return false;
}

bool Opt::simplifyInst(Inst* i) {
  i64 r;
  if (knownBits(i))
    return true;
  // Evaluate both constant arms, retaining the predicate when the results differ.
  if (i->ty == IT_W && isCmp(i->op)) {
    bool left = isC(i->args[0]);
    Inst *k = i->args[left ? 0 : 1], *s = i->args[left ? 1 : 0];
    if (isC(k) && s->op == Op::Select && isC(s->args[1]) && isC(s->args[2])) {
      auto compare = [&](i64 x, i64& result) {
        return foldBinary(i->op, s->ty, left ? k->imm : x, left ? x : k->imm, M->wordBits, result, (u32)i->imm);
      };
      i64 t, fval;
      if (compare(s->args[1]->imm, t) && compare(s->args[2]->imm, fval)) {
        Inst* c = s->args[0];
        if (t == fval)
          toConst(i, t, IT_W);
        else if (c->ty != IT_W)
          return false;
        else if (t && bounds(c).isBool())
          replace(i, c);
        else {
          bool invertBool = !t && bounds(c).isBool();
          i->imm = 0;
          i->ptr = false;
          return mutate2K(i, invertBool ? Op::Xor : t ? Op::Ne
                                                      : Op::Eq,
                          c, invertBool);
        }
        return true;
      }
    }
  }
  // of an operation with a constant too, the select of the results
  if (i->ty == IT_W && (i->op == Op::Add || (i->op >= Op::And && i->op <= Op::Xor)) && isC(i->args[1])) {
    Inst* s = i->args[0];
    i64 t, e;
    if (s->op == Op::Select && isC(s->args[1]) && isC(s->args[2]) && irRealUsers(s, 2) == 1 &&
        foldBinary(i->op, IT_W, s->args[1]->imm, i->args[1]->imm, M->wordBits, t) &&
        foldBinary(i->op, IT_W, s->args[2]->imm, i->args[1]->imm, M->wordBits, e)) {
      Inst* r = opBefore(i, Op::Select, s->args[0], wordBefore(i, t));
      addArg(r, wordBefore(i, e));
      replace(i, r);
      return true;
    }
  }
  if (i->op == Op::Select)
    return simplifySelect(i);
  // -(x < 0) -> x >> (W - 1), -((x >> k) & 1) -> x << (W - 1 - k) >> (W - 1)
  if (i->op == Op::Neg && i->ty == IT_W && irRealUsers(i->args[0], 2) == 1) {
    Inst *c = i->args[0], *x = nullptr;
    u32 W = M->wordBits;
    if (c->op == Op::LtS && !c->ptr && isK(c->args[1], 0) && c->args[0]->ty == IT_W) {
      x = c->args[0];
      if (c->imm && c->imm != W) {
        x = insertAt(i->bb, indexOf(i->bb, i), Op::SExt, IT_W, i->loc, x);
        x->imm = c->imm;
      }
    } else if (c->op == Op::And && isK(c->args[1], 1)) {
      Inst* s = c->args[0];
      if ((s->op == Op::ShrL || s->op == Op::ShrA) && isC(s->args[1]) && (u64)s->args[1]->imm < W)
        x = opBefore(i, Op::Shl, s->args[0], wordBefore(i, W - 1 - s->args[1]->imm));
    }
    if (x) {
      replace(i, opBefore(i, Op::ShrA, x, wordBefore(i, W - 1)));
      return true;
    }
  }
  // ((x >> k) & m) ==/!= 0 -> (x & (m << k)) ==/!= 0 when m << k fits in 31 bits
  auto shiftMaskZero = [&](Inst* a, u32 w) -> bool {
    if (a->ty != IT_W ||
        !((a->op == Op::And && isC(a->args[1])) ||
          (a->op == Op::ZExt && a->imm > 0 && a->imm < (i64)M->wordBits)))
      return false;
    Inst* s = a->args[0];
    if ((s->op != Op::ShrL && s->op != Op::ShrA) || s->ty != IT_W || !isC(s->args[1]))
      return false;
    u32 W = M->wordBits;
    u64 wmask = lowMask(w);
    u64 m = a->op == Op::And ? ((u64)a->args[1]->imm & wmask) : (((1ull << a->imm) - 1) & wmask);
    u64 k = (u64)s->args[1]->imm;
    for (Inst* u : a->users)
      if (u != i && !u->dead && u->op != Op::DbgValue && u->bb == i->bb)
        return false;
    if (!m || !k || k >= W || (m >> (W - k)) != 0)
      return false;
    u64 sm = m << k;
    if (sm > 0x7fffffff)
      return false;
    Inst* na = insertAt(i->bb, indexOf(i->bb, i), Op::And, IT_W, i->loc, s->args[0]);
    addArg(na, entryConst(f, na, (i64)sm, IT_W));
    setArg(i, 0, na);
    changed = true;
    return true;
  };
  if (i->op == Op::CondBr)
    return shiftMaskZero(i->args[0], M->wordBits) || foldRemZero(i);
  if (i->op == Op::Load)
    return foldLoad(i);
  // a call of a known function is direct where the conventions match (C's
  // pointer casts may change them)
  if (i->op == Op::CallInd) {
    if (i->args[0]->op == Op::Func && sameCallSig(M->funcs[(u32)i->args[0]->imm]->abi, M->sigs[(u32)i->imm])) {
      Inst* t = i->args[0];
      i->op = Op::Call;
      i->imm = t->imm;
      removeUser(t, i);
      i->args.erase(0);
      changed = true;
      return true;
    }
    if (devirtCall(i))
      return true;
  }
  // the zero lanes a reduction of one step starts from
  if (isVecTy(i->ty) && !isVecFloat(i->ty) && (i->op == Op::Add || i->op == Op::Or || i->op == Op::Xor))
    for (u32 k = 0; k < 2; k++)
      if (Inst* z = i->args[k]; z->op == Op::VSplat && isK(z->args[0], 0)) {
        replace(i, i->args[1 - k]);
        return true;
      }
  // lane masks are no scalar truth values
  if (isVecTy(i->ty) && (isCmp(i->op) || isFCmp(i->op)))
    return false;
  if (binary(i->op)) {
    Inst *a = i->args[0], *b = i->args[1];
    u8 rty = isCmp(i->op) || isFCmp(i->op) ? (u8)IT_W : i->ty;
    Simplified s;
    if (simplifyBinary(i->op, a, b, M->wordBits, s, (u32)i->imm)) {
      if (s.value)
        replace(i, s.value);
      else
        toConst(i, s.k, rty);
      return true;
    }
    // constants of commutative operations on the right, where the rules look
    if (commutative(i->op) && isC(a) && !isC(b)) {
      std::swap(i->args[0], i->args[1]);
      irEpoch++;
      changed = true;
      return true;
    }
    Inst* x;
    if (reassociate(i->op, a, b, M->wordBits, x, r)) {
      bool keepPtr = i->op == Op::Add && i->ptr && a->op == Op::Add && a->ptr;
      mutate2K(i, i->op, x, r);
      i->ptr = keepPtr;
      return true;
    }
    u32 W = M->wordBits;
    u64 wmask = lowMask(W);
    bool intScalar = !isFloatTy(a->ty) && !isWideTy(i->ty);
    auto invertCmp = [&]() -> bool {
      if (intScalar && (isCmp(a->op) || isFCmp(a->op)) && irRealUsers(a, 2) == 1 && invert(a)) {
        for (u32 k = a->users.n; k-- > 0;)
          if (a->users[k]->op == Op::DbgValue)
            dropArgs(a->users[k]);
        replace(i, a);
        return true;
      }
      return false;
    };
    auto cmpSameAddr = [&]() -> bool {
      if (!intScalar || a->ty != IT_W || (i->imm && (u32)i->imm != W))
        return false;
      i64 o0, o1;
      Inst *b0 = addrBase(a, o0), *b1 = addrBase(b, o1);
      // a local's address is never null
      if (b0->op == Op::Slot && isK(b, 0) && (i->op == Op::Eq || i->op == Op::Ne) && o0 >= 0 &&
          (u64)o0 <= (u64)f->slots[(u32)b0->imm].size) {
        toConst(i, i->op == Op::Ne, IT_W);
        return true;
      }
      if (b0->op == b1->op && b0->imm == b1->imm && (b0->op == Op::Slot || b0->op == Op::Global)) {
        u64 sz = b0->op == Op::Slot ? (u64)f->slots[(u32)b0->imm].size : M->globals[(u32)b0->imm].size;
        if (o0 >= 0 && o1 >= 0 && (u64)o0 <= sz && (u64)o1 <= sz) {
          bool res = i->op == Op::LtU ? o0 < o1 : i->op == Op::LeU ? o0 <= o1
                                              : i->op == Op::Eq    ? o0 == o1
                                                                   : o0 != o1;
          toConst(i, res ? 1 : 0, IT_W);
          return true;
        }
      }
      return false;
    };
    switch (i->op) {
    // exact IEEE-754 float identities: x / (±2^k) -> x * (±2^-k), FAdd/FSub/FMul with FNeg
    case Op::FDiv:
      if (isC(b) && (i->ty == IT_F16 || i->ty == IT_F32 || i->ty == IT_F64)) {
        u32 mb = i->ty == IT_F16 ? 10 : i->ty == IT_F32 ? 23
                                                        : 52;
        u32 eb = i->ty == IT_F16 ? 5 : i->ty == IT_F32 ? 8
                                                       : 11;
        u64 maxE = (1ull << eb) - 2;
        u64 bits = i->ty == IT_F16 ? (u64)b->imm & 0xffff : i->ty == IT_F32 ? (u64)b->imm & 0xffffffff
                                                                            : (u64)b->imm;
        u64 mant = bits & ((1ull << mb) - 1);
        u64 exp = (bits >> mb) & ((1ull << eb) - 1);
        if (!mant && exp >= 1 && exp <= maxE - 1) {
          u64 sign = bits & (1ull << (mb + eb));
          i64 inv = (i64)(sign | ((maxE - exp) << mb));
          return mutate2K(i, Op::FMul, a, inv, i->ty);
        }
      }
      break;
    case Op::FAdd:
      if (b->op == Op::FNeg || a->op == Op::FNeg) {
        Inst *fx = b->op == Op::FNeg ? a : b, *fy = (b->op == Op::FNeg ? b : a)->args[0];
        return mutate2(i, Op::FSub, fx, fy);
      }
      break;
    case Op::FSub:
      if (b->op == Op::FNeg)
        return mutate2(i, Op::FAdd, a, b->args[0]);
      break;
    case Op::FMul:
      if (a->op == Op::FNeg && b->op == Op::FNeg)
        return mutate2(i, Op::FMul, a->args[0], b->args[0]);
      // x * 2 -> x + x: exact, no constant, and a sum of it needs no FMA's latency
      if (Inst* two = b->op == Op::VSplat ? b->args[0] : b; isC(two) && (two->ty == IT_F64 ? two->imm == 1ll << 62 : two->ty == IT_F32 && two->imm == 1 << 30))
        return mutate2(i, Op::FAdd, a, a);
      break;
    case Op::Add:
      // a pointer's constant offset counts modulo 2^ptrBits
      if (i->ptr && M->ptrBits < W && isC(b) && b->imm != extConst(b->imm, M->ptrBits, true)) {
        setArg(i, 1, constBefore(i, extConst(b->imm, M->ptrBits, true), IT_W));
        changed = true;
        return true;
      }
      if (i->ty == IT_W) {
        if (foldLinear(i))
          return true;
        // disjoint fields
        if (a->op == Op::And && b->op == Op::And && isC(a->args[1]) && isC(b->args[1]) && !(a->args[1]->imm & b->args[1]->imm))
          return mutate2(i, Op::Or, a, b);
        if (b->op == Op::Neg && b->ty == IT_W)
          return mutate2(i, Op::Sub, a, b->args[0]);
        if (a->op == Op::Neg && a->ty == IT_W)
          return mutate2(i, Op::Sub, b, a->args[0]);
        // (x ^ s) + -s of an x below 2 * s -> the extension of its sign bit s
        if (u64 s = isC(b) ? (0 - (u64)b->imm) & wmask : 0; a->op == Op::Xor && isPow2(s) && isK(a->args[1], canonW((i64)s, W))) {
          Inst* x = a->args[0];
          u64 m = 2 * s - 1;
          if (m < wmask && !(bounds(x).uMask() & ~m)) {
            if (x->op == Op::And && isC(x->args[1]) && !(~(u64)x->args[1]->imm & m))
              x = x->args[0];
            Inst* n = wordBefore(i, W - 1 - log2u(s));
            return mutate2(i, Op::ShrA, opBefore(i, Op::Shl, x, n), n);
          }
        }
      }
      break;
    case Op::Sub:
      if (!intScalar)
        break;
      if (i->ty == IT_W) {
        if (foldLinear(i))
          return true;
        // a - (x + c) -> (a - x) + -c when a - x is already computed before i in the block
        if (b->op == Op::Add && b->ty == IT_W && isC(b->args[1])) {
          Inst* sx = b->args[0];
          u32 iPos = ~0u;
          for (Inst* u : a->users)
            if (u != i && !u->dead && u->op == Op::Sub && u->ty == IT_W && u->args[0] == a && u->args[1] == sx &&
                u->bb == i->bb) {
              if (iPos == ~0u)
                iPos = indexOf(i->bb, i);
              Inst** ip = i->bb->insts.p;
              for (u32 k = 0; k < iPos; k++)
                if (ip[k] == u)
                  return mutate2K(i, Op::Add, u, canonW((i64)(0 - (u64)b->args[1]->imm), W));
            }
        }
        // (2^k - 1) - x -> x ^ (2^k - 1) when x fits in k bits (no borrow)
        if (isC(a) && a->imm > 0) {
          u64 c = (u64)a->imm & wmask;
          if ((c & (c + 1)) == 0 && (bounds(b).uMask() & ~c) == 0)
            return mutate2(i, Op::Xor, b, a);
        }
        // c - clz(x) of an x not 0 -> the top bit's number (clz(x) ^ (n - 1)) plus c - (n - 1)
        if (isC(a) && b->op == Op::Clz && b->sign && isPow2((u64)b->imm) && irRealUsers(b, 2) == 1) {
          Inst* n = entryConst(f, i, b->imm - 1, IT_W);  // may move i
          n = insertAt(i->bb, indexOf(i->bb, i), Op::Xor, IT_W, i->loc, b, n);
          return mutate2K(i, Op::Add, n, canonW((i64)((u64)a->imm - (u64)b->imm + 1), W));
        }
        // x - ((x >> k) << k) -> x & ((1 << k) - 1)
        if (b->op == Op::Shl && b->ty == IT_W && isC(b->args[1])) {
          Inst* sh = b->args[0];
          u64 k = (u64)b->args[1]->imm;
          if (k > 0 && k < W && (sh->op == Op::ShrA || sh->op == Op::ShrL) && sh->ty == IT_W &&
              sh->args[0] == a && isC(sh->args[1]) && (u64)sh->args[1]->imm == k)
            return mutate2K(i, Op::And, a, canonW((i64)((1ull << k) - 1), W));
        }
        // x - (x & c) -> x & ~c
        if (b->op == Op::And && b->args[0] == a && isC(b->args[1]))
          return mutate2K(i, Op::And, a, ~b->args[1]->imm);
        // 0 - x becomes neg x
        if (isK(a, 0))
          return toUnary(i, Op::Neg, b);
      }
      // x - c becomes x + -c, so equal sums meet in CSE
      if (isC(b))
        return mutate2K(i, Op::Add, a, canonW((i64)(0 - (u64)b->imm), W), b->ty);
      break;
    case Op::Mul:
      if (!intScalar)
        break;
      // x * -1 -> -x
      if (i->ty == IT_W && isK(b, -1))
        return toUnary(i, Op::Neg, a);
      // strength reduction of a multiplication by a power of two
      if (isC(b) && b->imm > 1 && isPow2((u64)b->imm))
        return mutate2K(i, Op::Shl, a, log2u((u64)b->imm));
      // (x << c) * k -> x * (k << c), unless the constant gets long
      if (i->ty == IT_W && isC(b) && a->op == Op::Shl && isC(a->args[1]) && (u64)a->args[1]->imm < W && irRealUsers(a, 2) == 1) {
        i64 k = canonW((i64)((u64)b->imm << a->args[1]->imm), W);
        if (k == (i32)k || b->imm != (i32)b->imm)
          return mutate2K(i, Op::Mul, a->args[0], k);
      }
      // x * -k -> -(x * k) beside another x * k, in the bits i's users read
      if (i->ty == IT_W && isC(b) && !isC(a)) {
        u32 d = std::min(std::max(demand(i), 1u), W);
        u32 s = 64 - d;
        i64 k = (i64)((0 - (u64)b->imm) << s) >> s;
        constexpr u32 MAX = 32;
        u32 seen = 0;
        for (u32 j = 0; k > 1 && j < a->users.n && seen < MAX; j++) {
          Inst* u = a->users[j];
          seen += u->op != Op::DbgValue;
          if (u != i && u->op == Op::Mul && u->args[0] == a && isK(u->args[1], k)) {
            if (d < W)
              forgetBounds(i);
            return toUnary(i, Op::Neg, opBefore(i, Op::Mul, a, entryConst(f, i, k, IT_W)));
          }
        }
      }
      break;
    case Op::And:
      // An outer mask discards all the bits one operand of the inner OR can set.
      for (u32 k = 0; k < 2 && i->ty == IT_W && isC(b) && a->op == Op::Or && a->ty == IT_W; k++)
        if (!(~knownZeroBits(a->args[k], W) & (u64)b->imm & wmask))
          return mutate2(i, Op::And, a->args[1 - k], b);
      // ((x & m1) | k) & m2 -> (x & (m1 & m2)) | (k & m2)
      if (i->ty == IT_W && isC(b) && a->op == Op::Or && isC(a->args[1]) && irRealUsers(a, 2) == 1 &&
          a->args[0]->op == Op::And && isC(a->args[0]->args[1])) {
        Inst* y = a->args[0];
        Inst* m = entryConst(f, i, y->args[1]->imm & b->imm, IT_W);
        Inst* x = insertAt(i->bb, indexOf(i->bb, i), Op::And, IT_W, i->loc, y->args[0], m);
        return mutate2K(i, Op::Or, x, a->args[1]->imm & b->imm);
      }
      // (-x) & 2^k -> x << k (or x when k == 0) for 1-bit x
      if (i->ty == IT_W && isC(b) && a->op == Op::Neg && a->ty == IT_W && irRealUsers(a, 2) == 1 && bounds(a->args[0]).isBool()) {
        u64 u = (u64)b->imm & wmask;
        if (u && isPow2(u)) {
          if (u == 1) {
            replace(i, a->args[0]);
            return true;
          }
          return mutate2K(i, Op::Shl, a->args[0], log2u(u));
        }
      }
      if (joinTests(i))
        return true;
      break;
    case Op::Or:
      if (i->ty != IT_W)
        break;
      if (choose(i))
        return true;
      // (x & c1) | (x & c2) -> x & (c1 | c2)
      if (a->op == Op::And && b->op == Op::And && a->args[0] == b->args[0] && isC(a->args[1]) && isC(b->args[1]))
        return mutate2K(i, Op::And, a->args[0], canonW((i64)((u64)(a->args[1]->imm | b->args[1]->imm)), W));
      // A following OR restores every bit the AND could clear.
      if (isC(b) && a->op == Op::And && isC(a->args[1]) && !(bounds(a->args[0]).uMask() & ~(u64)(a->args[1]->imm | b->imm)))
        return mutate2(i, Op::Or, a->args[0], b);
      if ((!expanded && (byteTree(i) || rotation(i))) || joinTests(i))
        return true;
      // (y ^ c1) | c2 -> y ^ (c1 | c2) when bits of c2 are known zero in y and c1
      if (isC(b) && a->op == Op::Xor && a->ty == IT_W && isC(a->args[1])) {
        Inst* y = a->args[0];
        u32 wy = width(y);
        u64 c1 = (u64)a->args[1]->imm & wmask, c2 = (u64)b->imm & wmask;
        u64 low = lowMask(wy);
        if (wy < W && (c2 & low) == 0 && (c1 & c2) == 0)
          return mutate2K(i, Op::Xor, y, canonW((i64)(c1 | c2), W));
      }
      break;
    case Op::Xor:
      // Xor(VUnpack.u(x), VSplat(2^(8*size)-1)) -> VUnpack.u(Not(x))
      if (isVecTy(i->ty) && !isVecFloat(i->ty)) {
        for (u32 k = 0; k < 2; k++) {
          Inst *u = i->args[k], *sp = i->args[1 - k];
          if (u->op == Op::VUnpack && !u->sign && u->size && u->size == laneBytes(u->args[0]->ty) &&
              sp->op == Op::VSplat && isC(sp->args[0]) && (M->vec.caps[u->args[0]->ty - IT_V8] & VC_LOGIC)) {
            u64 mask = (1ull << (8 * u->size)) - 1;
            if ((u64)sp->args[0]->imm == mask) {
              Inst* nx = insertAt(i->bb, indexOf(i->bb, i), Op::Not, u->args[0]->ty, i->loc, u->args[0]);
              i->imm = u->imm;
              i->size = u->size;
              i->sign = false;
              return toUnary(i, Op::VUnpack, nx);
            }
          }
        }
      }
      // (x & c1) ^ (x & c2) -> x & (c1 ^ c2)
      if (i->ty == IT_W && a->op == Op::And && b->op == Op::And && a->args[0] == b->args[0] && isC(a->args[1]) && isC(b->args[1]))
        return mutate2K(i, Op::And, a->args[0], canonW((i64)((u64)(a->args[1]->imm ^ b->args[1]->imm)), W));
      // (x - 1) ^ -1 -> -x
      if (i->ty == IT_W && isK(b, -1) &&
          ((a->op == Op::Add && a->ty == IT_W && isK(a->args[1], -1)) ||
           (a->op == Op::Sub && a->ty == IT_W && isK(a->args[1], 1))))
        return toUnary(i, Op::Neg, a->args[0]);
      if (isK(b, 1) && invertCmp())
        return true;
      if (i->ty == IT_W && choose(i))
        return true;
      break;
    case Op::RotL:
    case Op::RotR:
      if (!expanded && i->ty == IT_W && isC(b) && a->op == Op::Or && irSoleUser(a) && byteTree(i))
        return true;
      break;
    case Op::Shl:
      if (sameShifted(i) || negCount(i))
        return true;
      if (i->ty != IT_W || !isC(b) || (u64)b->imm >= W)
        break;
      // (x << c1) << c2 -> x << (c1 + c2)
      if (a->op == Op::Shl && a->ty == IT_W && isC(a->args[1]) && (u64)a->args[1]->imm < W &&
          (u64)a->args[1]->imm + (u64)b->imm < W)
        return mutate2K(i, Op::Shl, a->args[0], a->args[1]->imm + b->imm);
      // The left shift discards any sign fill. Mask the lost low bits only
      // when the smaller scale now folds into an add.
      if ((a->op == Op::ShrL || a->op == Op::ShrA) && a->ty == IT_W && isC(a->args[1]) && (u64)a->args[1]->imm <= (u64)b->imm &&
          irRealUsers(a, 2) == 1) {
        u32 n = (u32)a->args[1]->imm, m = (u32)b->imm;
        Inst* x = a->args[0];
        if (n && (knownZeroBits(x, W) & lowMask(n)) == lowMask(n))
          return mutate2K(i, Op::Shl, x, m - n);
        // (a mask every target has as an immediate)
        if (n == m && n && n < 12)
          return mutate2K(i, Op::And, x, (i64)~lowMask(n));
        Inst* u = irSoleUser(i);
        if (n && n < 32 && u && u->op == Op::Add && (M->shAdd >> (m - n) & 1) && !(M->shAdd >> m & 1)) {
          Inst* k = entryConst(f, i, (i64)~lowMask(n), IT_W);
          Inst* masked = insertAt(i->bb, indexOf(i->bb, i), Op::And, IT_W, i->loc, x, k);
          return mutate2K(i, Op::Shl, masked, m - n);
        }
      }
      break;
    case Op::ShrL:
    case Op::ShrA:
      if (sameShifted(i) || negCount(i))
        return true;
      if (i->ty != IT_W || !isC(b) || (u64)b->imm >= W)
        break;
      // (x >> c1) >> c2 -> x >> (c1 + c2)
      if (a->op == i->op && a->ty == IT_W && isC(a->args[1]) && (u64)a->args[1]->imm < W &&
          (u64)a->args[1]->imm + (u64)b->imm < W)
        return mutate2K(i, i->op, a->args[0], a->args[1]->imm + b->imm);
      // (x << c) >>u c -> ZExt/And, (x << c) >>s c -> SExt
      if (a->op == Op::Shl && a->ty == IT_W && isC(a->args[1]) && a->args[1]->imm == b->imm &&
          (u64)b->imm > 0 && irRealUsers(a, 2) == 1) {
        u32 rem = W - (u32)b->imm;
        if (rem == 8 || rem == 16 || rem == 32) {
          i->imm = rem;
          return toUnary(i, i->op == Op::ShrL ? Op::ZExt : Op::SExt, a->args[0]);
        }
        if (i->op == Op::ShrL)
          return mutate2K(i, Op::And, a->args[0], canonW((i64)((1ull << rem) - 1), W));
      }
      // sext32(x << c) >>s c -> SExt(32-c, x); zext32(x << c) >>u c -> ZExt(32-c, x)
      if (W > 32 && a->op == (i->op == Op::ShrA ? Op::SExt : Op::ZExt) && a->imm == 32 &&
          a->args[0]->op == Op::Shl && a->args[0]->ty == IT_W && isC(a->args[0]->args[1]) &&
          a->args[0]->args[1]->imm == b->imm && (b->imm == 24 || b->imm == 16)) {
        i->imm = 32 - b->imm;
        return toUnary(i, i->op == Op::ShrA ? Op::SExt : Op::ZExt, a->args[0]->args[0]);
      }
      // (x ^ c) >>u k -> (x >>u k) ^ (c >>u k) when xor has one user: smaller
      // constant and exposes (x >>u k) for CSE
      if (i->op == Op::ShrL && a->op == Op::Xor && a->ty == IT_W && isC(a->args[1]) &&
          irRealUsers(a, 2) == 1 && b->imm > 0) {
        Inst* sh = insertAt(i->bb, indexOf(i->bb, i), Op::ShrL, IT_W, i->loc, a->args[0], b);
        return mutate2K(i, Op::Xor, sh, canonW((i64)(((u64)a->args[1]->imm & wmask) >> (u32)b->imm), W));
      }
      break;
    case Op::LtS:
    case Op::LeS:
      // (x - y) <s 0 -> x <s y (and <=s, and 0 <s/<=s (x - y)) when x - y cannot overflow
      if (intScalar && a->ty == IT_W) {
        u32 w = i->imm ? (u32)i->imm : W;
        bool rev = isK(a, 0) && b->op == Op::Sub;
        Inst* d = rev ? b : isK(b, 0) && a->op == Op::Sub ? a
                                                          : nullptr;
        if (d && irRealUsers(d, 2) == 1 && signWidth(d->args[0]) < w && signWidth(d->args[1]) < w)
          return mutate2(i, i->op, d->args[rev], d->args[!rev]);
      }
      break;
    case Op::LtU:
    case Op::LeU:
      // unsigned zero/one boundary compares
      if (intScalar && i->ty == IT_W) {
        if (i->op == Op::LtU && isK(b, 0)) {
          toConst(i, 0, IT_W);
          return true;
        }
        if (i->op == Op::LeU && isK(a, 0)) {
          toConst(i, 1, IT_W);
          return true;
        }
        if ((i->op == Op::LeU && isK(b, 0)) || (i->op == Op::LtU && isK(b, 1)))
          return mutate2(i, Op::Eq, a, isK(b, 0) ? b : entryConst(f, i, 0, b->ty));
        if ((i->op == Op::LtU && isK(a, 0)) || (i->op == Op::LeU && isK(a, 1)))
          return mutate2(i, Op::Ne, b, isK(a, 0) ? a : entryConst(f, i, 0, a->ty));
        // Bitcast of finite IToF f64 is strictly below 0xfff0000000000000 (never -Inf/NaN)
        if (W == 64 && !i->imm && isC(b) && (u64)b->imm >= 0xfff0000000000000ull &&
            a->op == Op::Bitcast && a->args[0]->op == Op::IToF && a->args[0]->ty == IT_F64) {
          toConst(i, 1, IT_W);
          return true;
        }
        // the carry of a sum whose operands share no bit
        if (i->op == Op::LtU && a->op == Op::Add && a->ty == IT_W && (a->args[0] == b || a->args[1] == b)) {
          u64 x = ~knownZeroBits(a->args[0], W);
          if (!(x & ~knownZeroBits(a->args[1], W) & (i->imm ? lowMask((u32)i->imm) : wmask))) {
            toConst(i, 0, IT_W);
            return true;
          }
        }
      }
      return cmpSameAddr();
    case Op::Eq:
    case Op::Ne:
      if (((i->op == Op::Eq && isK(b, 0)) || (i->op == Op::Ne && isK(b, 1))) && invertCmp())
        return true;
      // IToF never produces -0.0 (0 converts to +0.0)
      if (intScalar && i->ty == IT_W && !i->imm && isC(b) && a->op == Op::Bitcast && a->args.n == 1 &&
          a->args[0]->op == Op::IToF &&
          ((W == 64 && a->args[0]->ty == IT_F64 && (u64)b->imm == 0x8000000000000000ull) ||
           (W == 32 && a->args[0]->ty == IT_F32 && (u32)b->imm == 0x80000000u))) {
        toConst(i, i->op == Op::Ne ? 1 : 0, IT_W);
        return true;
      }
      if (intScalar && i->ty == IT_W && isK(b, 0) && (bitValue(i) || shiftMaskZero(a, i->imm ? (u32)i->imm : W)))
        return true;
      return cmpSameAddr();
    case Op::UMin:
    case Op::SMin:
      // min(x + y, 2^w - 1) -> uaddsat_w(x, y) when x, y fit in w bits
      if (!expanded && i->ty == IT_W && isC(b) && a->op == Op::Add && a->ty == IT_W) {
        u64 u = (u64)b->imm & wmask;
        for (u32 w : {8u, 16u, 32u}) {
          if (w >= W || u != (1ull << w) - 1)
            continue;
          Inst *mx = a->args[0], *my = a->args[1];
          if (width(mx) <= w && width(my) <= w) {
            i->imm = w;
            return mutate2(i, Op::UAddSat, mx, my);
          }
        }
      }
      break;
    case Op::FLt:
    case Op::FLe:
    case Op::FEq:
    case Op::FNe:
      // Integer comparison through IToF, one side exact: rounding the other does not move it past that one
      if (i->ty == IT_W && a->op == Op::IToF && b->op == Op::IToF &&
          a->args.n == 1 && b->args.n == 1 && a->ty == b->ty && a->sign == b->sign &&
          (a->ty == IT_F64 || a->ty == IT_F32) && a->args[0]->ty == IT_W && b->args[0]->ty == IT_W) {
        u32 mb = a->ty == IT_F64 ? 53u : 24u;
        Inst *ax = a->args[0], *bx = b->args[0];
        if (bounds(ax).fits(mb, a->sign) || bounds(bx).fits(mb, b->sign)) {
          Op nop = i->op == Op::FEq   ? Op::Eq
                   : i->op == Op::FNe ? Op::Ne
                   : i->op == Op::FLt ? (a->sign ? Op::LtS : Op::LtU)
                                      : (a->sign ? Op::LeS : Op::LeU);
          i->imm = 0;
          return mutate2(i, nop, ax, bx);
        }
        // feq(itof.s(ext_w(ftoi.s(itof.s(x)))), itof.s(x)) == eq(ext_w(x), x)
        // Exact for all 64-bit signed x when w <= 32 because every w-bit integer
        // and its boundaries +/-2^(w-1) (or 2^w) are exact in f64.
        if (W == 64 && a->ty == IT_F64 && a->sign && (i->op == Op::FEq || i->op == Op::FNe)) {
          for (u32 side = 0; side < 2; side++) {
            Inst *ex = side ? bx : ax, *raw = side ? a : b;
            if ((ex->op == Op::SExt || ex->op == Op::ZExt) && ex->imm > 0 && ex->imm <= 32 &&
                ex->args[0]->op == Op::FToI && ex->args[0]->sign && ex->args[0]->args.n == 1 &&
                ex->args[0]->args[0] == raw) {
              Inst* rx = raw->args[0];
              Inst* ne = insertAt(i->bb, indexOf(i->bb, i), ex->op, IT_W, i->loc, rx);
              ne->imm = ex->imm;
              i->imm = 0;
              return mutate2(i, i->op == Op::FEq ? Op::Eq : Op::Ne, ne, rx);
            }
          }
        }
      }
      break;
    default: break;
    }
    return false;
  }
  if (i->op == Op::Crc32 && isC(i->args[0]) && isC(i->args[1])) {
    toConst(i, canonTy((i64)foldCrc32((u32)i->args[0]->imm, (u64)i->args[1]->imm, i->size, i->aux != 0), i->ty, M->wordBits),
            i->ty);
    return true;
  }
  // the integer of two words (FT_FCVT64)
  if (i->op == Op::IToF && i->args.n == 2) {
    Inst *lo = i->args[0], *hi = i->args[1];
    u32 w = M->wordBits;
    if (!isC(lo) || !isC(hi) ||
        !foldUnary(Op::IToF, i->ty, IT_I64, (i64)(((u64)lo->imm & (~0ull >> (64 - w))) | (u64)hi->imm << w), 0,
                   i->sign, w, r))
      return false;
    toConst(i, r, i->ty);
    return true;
  }
  if (unary(i->op)) {
    Inst* a = i->args[0];
    if (isC(a) && foldUnary(i->op, i->ty, a->ty, a->imm, i->imm, i->sign, M->wordBits, r)) {
      toConst(i, r, i->ty);
      return true;
    }
    if ((i->op == Op::Neg || i->op == Op::Not || i->op == Op::FNeg) && a->op == i->op) {
      replace(i, a->args[0]);
      return true;
    }
    // i converts the integer x back, with imm 2 the high one of two words
    auto toWord = [&](Inst* x) {
      if (i->imm != 2) {
        replace(i, x);
      } else if (!i->sign) {
        toConst(i, 0, IT_W);
      } else {
        dropArgs(i);
        i->op = Op::ShrA;
        i->imm = 0;
        i->sign = false;
        addArg(i, x);
        addArg(i, entryConst(f, i, M->wordBits - 1, IT_W));
        changed = true;
      }
      return true;
    };
    if (i->op == Op::FToI && a->op == Op::IToF && a->args.n == 1 && i->sign == a->sign &&
        i->ty == a->args[0]->ty && (a->ty == IT_F64 || a->ty == IT_F32)) {
      Inst* ax = a->args[0];
      bool ok = bounds(ax).fits(a->ty == IT_F64 ? 53u : 24u, a->sign);
      // Small-step ascending loop IV dominated by an integer upper-bound compare (e.g. `i < arr.length`) fits in f64
      if (!ok && a->ty == IT_F64 && a->sign && ax->op == Op::Phi && ax->args.n == 2 && ax->bb->preds.n == 2) {
        auto isBoundedIv = [&](Inst* initV, Inst* stepV, Block* stepPred) -> bool {
          if (!bounds(initV).fits(51u, true) || stepV->op != Op::Add || stepV->args.n != 2)
            return false;
          Inst* k = (stepV->args[0] == ax && isC(stepV->args[1]))   ? stepV->args[1]
                    : (stepV->args[1] == ax && isC(stepV->args[0])) ? stepV->args[0]
                                                                    : nullptr;
          if (!k || k->imm <= 0 || k->imm > 65536)
            return false;
          ensureDominators(f);
          for (Inst* u : ax->users) {
            if (u->dead || (u->op != Op::LtS && u->op != Op::LtU && u->op != Op::LeS && u->op != Op::LeU) || u->args[0] != ax)
              continue;
            const bool sg = u->op == Op::LtS || u->op == Op::LeS;
            if ((u->imm && (u32)u->imm < M->wordBits) || !bounds(u->args[1]).fits(51u, sg))
              continue;
            Block* cb = u->bb;
            Inst* t = cb->term();
            if (t && t->op == Op::CondBr && t->args[0] == u && t->tgt[0] != t->tgt[1] &&
                t->tgt[0]->preds.n == 1 && irDominates(f, t->tgt[0], i->bb) &&
                (!sg || irDominates(f, t->tgt[0], stepPred)))
              return true;
          }
          return false;
        };
        if (isBoundedIv(ax->args[0], ax->args[1], ax->bb->preds[1]) ||
            isBoundedIv(ax->args[1], ax->args[0], ax->bb->preds[0]))
          ok = true;
      }
      if (ok)
        return toWord(ax);
    }
    if (i->op == Op::FAbs) {
      if (a->op == Op::FAbs) {
        replace(i, a);
        return true;
      }
      if (a->op == Op::FNeg)
        return mutate1(i, Op::FAbs, a->args[0]);
    }
    // bits only read as a float are loaded as one, once words are no longer joined
    if (i->op == Op::Bitcast && a->op == Op::Load && postVec && !a->vol && !a->aux && !a->imm && a->ty == IT_W &&
        (i->ty == IT_F32 || i->ty == IT_F64) && a->size == floatBits(i->ty) / 8) {
      bool all = true;
      for (Inst* u : a->users)
        all &= u->op == Op::DbgValue || (u->op == Op::Bitcast && u->ty == i->ty);
      if (all) {
        a->ty = i->ty;
        a->sign = false;
        for (u32 k = a->users.n; k-- > 0;) {
          Inst* u = a->users[k];
          if (u->op == Op::DbgValue)
            dropArgs(u);
          else if (u != i)
            replace(u, a);
        }
        replace(i, a);
        return true;
      }
    }
    if (i->op == Op::Bitcast && a->op == Op::Bitcast && i->ty == a->args[0]->ty &&
        (isFloatTy(i->ty) ||
         (a->ty == IT_F64 && (i->ty == IT_I64 || M->wordBits == 64)) ||
         (a->ty == IT_F32 && i->ty == IT_W && M->wordBits == 32) ||
         width(a->args[0]) <= (a->ty == IT_F16 ? 16u : a->ty == IT_F32 ? 32u
                                                                       : 64u))) {
      replace(i, a->args[0]);
      return true;
    }
    if (i->op == Op::FToI && a->op == Op::Phi && i->args.n == 1 && i->ty == IT_W &&
        (a->ty == IT_F64 || a->ty == IT_F32) && a->bb && a->args.n >= 2) {
      u32 mb = a->ty == IT_F64 ? 53u : 24u;
      for (Inst* p : a->bb->insts) {
        if (p->op != Op::Phi)
          break;
        if (p->dead || p->ty != IT_W || p->args.n != a->args.n)
          continue;
        bool match = true;
        for (u32 k = 0; k < a->args.n && match; k++) {
          Inst *fa = a->args[k], *ia = p->args[k];
          if (fa->op == Op::IToF && fa->args.n == 1 && fa->ty == a->ty && fa->sign == i->sign &&
              fa->args[0] == ia && bounds(ia).fits(mb, i->sign))
            continue;
          if (isC(fa) && isC(ia)) {
            double dv = 0;
            if (a->ty == IT_F64) {
              u64 b64 = (u64)fa->imm;
              memcpy(&dv, &b64, 8);
            } else {
              u32 b32 = (u32)fa->imm;
              float fv = 0;
              memcpy(&fv, &b32, 4);
              dv = (double)fv;
            }
            i64 iv = ia->imm;
            if (i->sign ? (bounds(ia).fitsS(mb) && (double)iv == dv) : (bounds(ia).fitsU(mb) && (double)(u64)iv == dv))
              continue;
          }
          match = false;
        }
        if (match)
          return toWord(p);
      }
    }
    // ~(x - 1) -> -x
    if (i->op == Op::Not && i->ty == IT_W &&
        ((a->op == Op::Add && a->ty == IT_W && isK(a->args[1], -1)) ||
         (a->op == Op::Sub && a->ty == IT_W && isK(a->args[1], 1))))
      return mutate1(i, Op::Neg, a->args[0]);
    if (i->op == Op::Abs && i->ty == IT_W) {
      if (a->op == Op::Abs || bounds(a).nonNeg(M->wordBits)) {
        replace(i, a);
        return true;
      }
      if (a->op == Op::Neg && a->ty == IT_W)
        return mutate1(i, Op::Abs, a->args[0]);
      // (a saturating absolute value is exact then)
      if (!i->aux && bounds(a).s < M->wordBits)
        i->aux = 1;
    }
    // an extension of a value already extended at most as wide
    if ((i->op == Op::SExt || i->op == Op::ZExt) && a->op == i->op && a->imm <= i->imm) {
      replace(i, a);
      return true;
    }
    if (loadExtends(i)) {
      replace(i, a);
      return true;
    }
    return (i->op == Op::SExt || i->op == Op::ZExt) && i->imm == 32 && a->op == Op::Select && chosenExtended(i);
  }
  if (i->op == Op::Phi)
    return simplifyPhi(i);
  return false;
}

// A sum's leaves with their multiples, equal ones combined (Briggs and
// Cooper, "Effective partial redundancy elimination", PLDI 1994): of one
// value at most, x * k + c, where that takes fewer operations than the sum
RIVR_NOINLINE bool Opt::foldLinear(Inst* i) {
  static constexpr u32 maxNodes = 32;
  u32 W = M->wordBits, nodes = 0, leaves = 0, own = 0;
  struct Term {
    Inst* x;
    u64 k;
  };
  SmallVec<Term, 4> terms;
  u64 c = 0;
  // own: the operations only this sum uses
  auto walk = [&](auto&& self, Inst* x, u64 k, bool mine) -> bool {
    if (++nodes > maxNodes)
      return false;
    if (isC(x)) {
      c += k * (u64)x->imm;
      return true;
    }
    mine = mine && (x == i || irRealUsers(x, 2) == 1);
    bool one = (x->op == Op::Shl || x->op == Op::Mul) && isC(x->args[1]);
    if (x->ty == IT_W && (x->op == Op::Add || x->op == Op::Sub || (one && (x->op == Op::Mul || (u64)x->args[1]->imm < W)))) {
      own += mine;
      if (one)
        return self(self, x->args[0], x->op == Op::Mul ? k * (u64)x->args[1]->imm : k << x->args[1]->imm, mine);
      return self(self, x->args[0], k, mine) && self(self, x->args[1], x->op == Op::Sub ? 0 - k : k, mine);
    }
    leaves++;
    for (Term& t : terms)
      if (t.x == x) {
        t.k += k;
        return true;
      }
    terms.push({x, k});
    return true;
  };
  if (!walk(walk, i, 1, true))
    return false;
  Term r{nullptr, 0};
  for (const Term& t : terms)
    if (t.k & wmask()) {
      if (r.x)
        return false;
      r = {t.x, t.k & wmask()};
    }
  if (leaves < 2 && own < 3)
    return false;
  c = (u64)canonW((i64)(c & wmask()), W);
  if (!r.x) {
    toConst(i, (i64)c, IT_W);
    return true;
  }
  bool shift = isPow2(r.k);
  // a product the expansion makes of shifts and adds costs them, by its
  // constant's signed digits (Expand::mulK)
  u32 product = 1;
  if (!shift) {
    u64 mk = (u64)canonW((i64)r.k, W);
    u32 d = (u32)__builtin_popcountll((mk * 3) ^ mk);
    u32 steps = d > 1 ? 2 * d - 2 + !(mk & 1) : 1u;
    product = M->mulDigits > 1 ? std::min(steps, 2u * M->mulDigits) : 3;
  }
  u32 cost = (r.k != 1 ? shift ? 1 : product : 0) + (c != 0);
  if (cost >= own || (!shift && !(M->features & FT_MUL)))
    return false;
  if (!cost) {
    replace(i, r.x);
    return true;
  }
  Inst* x = r.x;
  if (r.k != 1) {
    Op op = shift ? Op::Shl : Op::Mul;
    i64 k = shift ? (i64)log2u(r.k) : canonW((i64)r.k, W);
    if (!c)
      return mutate2K(i, op, x, k);
    x = opBefore(i, op, x, wordBefore(i, (u64)k));
  }
  return mutate2K(i, Op::Add, x, (i64)c);
}

static inline bool simplifiableOp(Op op) {
  static_assert((u32)Op::Ret < 64, "simplifiableOp mask assumes Op::Ret < 64");
  constexpr u64 lo = (1ull << (u32)Op::Const) | (1ull << (u32)Op::Arg) | (1ull << (u32)Op::Slot) |
                     (1ull << (u32)Op::Global) | (1ull << (u32)Op::Func) | (1ull << (u32)Op::Store) |
                     (1ull << (u32)Op::Br) | (1ull << (u32)Op::Ret);
  u32 o = (u32)op;
  if (o < 64)
    return !(lo & (1ull << o));
  return op != Op::DbgValue && op != Op::SlotEnd;
}

void Opt::simpPush(Inst* x) {
  if (!x || x->dead || !simplifiableOp(x->op))
    return;
  if (x->id >= simpIn.n)
    simpIn.resize(f->nextId);
  if (!simpIn[x->id]) {
    simpIn[x->id] = 1;
    simpWl.push(x);
  }
}

// Runs the rules over what changed since the last call (Inst::touched), its
// users and theirs, all where a phase begins whose rules differ, then over
// what the rules change. Known widths stay true while they keep every value
void Opt::simplify() {
  if (simpEpoch == irEpoch && simpCfgEpoch == f->cfgEpoch)
    return;
  if (wEpoch != irEpoch)
    wEpoch = 0;
  wKeep = true;
  u32 next0 = f->realIds;
  simpWl.clear();
  simpIn.resize(f->nextId);
  if (simpIn.n)
    memset(simpIn.p, 0, simpIn.n);
  simpActive = true;
  auto notify = [&](Inst* i, u32 id0) {
    if (!i->dead) {
      simpPush(i);
      for (Inst* u : i->users)
        simpPush(u);
      if (f->nextId > id0)
        for (Inst* a : i->args)
          if (a->id >= id0)
            simpPush(a);
    }
  };
  auto runInst = [&](Inst* i) {
    if (!i->dead && i->op == Op::Store && !expanded && storedBytes(i))
      changed = true;
    if (i->dead || !simplifiableOp(i->op))
      return;
    u32 id0 = f->nextId;
    bool any = false;
    for (u32 step = 0; step < 8; step++) {
      if (!simplifyInst(i))
        break;
      any = true;
      if (i->dead || !simplifiableOp(i->op))
        break;
    }
    if (any)
      notify(i, id0);
  };
  bool all = simpPhase != phase();
  simpPhase = phase();
  Vec<u8>& near = scrByte;
  near.clear();
  near.resize(f->nextId);
  for (Block* b : f->blocks)
    for (u32 k = 0; k < b->insts.n; k++) {
      Inst* i = b->insts[k];
      u8 n = i->touched ? 4 : 1;
      for (Inst* a : i->args)
        if (a->id < near.n)
          n = std::max(n, near[a->id]);
      n--;
      if (i->id < near.n)
        near[i->id] = n;
      if (n || all) {
        i->touched = false;
        runInst(i);
      }
    }
  while (simpWl.n) {
    Inst* i = simpWl.back();
    simpWl.pop();
    simpIn[i->id] = 0;
    runInst(i);
  }
  simpActive = false;
  wKeep = false;
  if (wEpoch && f->realIds == next0)
    wEpoch = irEpoch;
  simpEpoch = irEpoch;
  simpCfgEpoch = f->cfgEpoch;
}

u64 Opt::rankOf(Inst* x) { return isC(x) ? 0 : x->id < rank.n ? rank[x->id]
                                                              : 0; }

Inst* Opt::emit(Op op, Inst* x, Inst* y, Block* b, u32& j, Loc loc) {
  Inst* a = op2(op, x, y, b, j, loc);
  a->ty = x->ty;
  rank.resize(f->nextId);
  rank[a->id] = (rankOf(x) > rankOf(y) ? rankOf(x) : rankOf(y)) + 1;
  return a;
}

RIVR_NOINLINE void Opt::ranks() {
  const Vec<Block*>& po = irRPO(f);
  rank.assign(f->nextId, 0);
  for (u32 n = 0; n < po.n; n++)
    for (Inst* i : po[n]->insts) {
      u64 r = (u64)(n + 1) << 32;
      // phis, loads and effects rank as their block (no expressions); x and ~x alike
      bool expr = i->op != Op::Phi && i->op != Op::Load && isPure(i);
      u32 d = i->op != Op::Not && i->op != Op::Neg;
      for (Inst* a : i->args)
        if (expr && rankOf(a) + d > r)
          r = rankOf(a) + d;
      rank[i->id] = r;
    }
}

// by block id: the header of the outermost natural loop around it (its root
// loop in loopForest), -1 none
RIVR_NOINLINE void Opt::outerLoops() {
  outerLoop.assign(f->blocks.n, -1);
  if (!hasLoops())
    return;
  loopForest();
  for (u32 l = 0; l < loopParent.n; l++)
    if (loopParent[l] < 0)
      for (u32 k : loopBlocks[l])
        outerLoop[k] = (i32)loopBlocks[l][0];
  for (Vec<u64>& w : feedBits)
    w.clear();
  phiNo.resize(f->nextId);
  u32 no = 0;
  for (Block* b : irRPO(f))
    for (Inst* i : b->insts)
      if (i->op == Op::Phi)
        phiNo[i->id] = no++;
}

// by instruction: the phis 64 g on that it feeds through operations of the
// same outermost loop's iteration, a bit each; uses follow their operation in RPO
RIVR_NOINLINE const Vec<u64>& Opt::feeds(u32 g) {
  if (feedBits.n <= g)
    feedBits.resize(g + 1);
  Vec<u64>& w = feedBits[g];
  if (w.n)
    return w;
  w.assign(f->nextId, 0);
  const Vec<Block*>& po = irRPO(f);
  auto feed = [&](Inst* i, u64 to) {
    if (to && !i->dead)
      for (Inst* a : i->args)
        if (outerLoop[a->bb->id] == outerLoop[i->bb->id])
          w[a->id] |= to;
  };
  // the phis first: a header's precede what feeds them
  for (Block* b : po)
    for (u32 k = 0; outerLoop[b->id] >= 0 && k < b->insts.n && b->insts[k]->op == Op::Phi; k++)
      if (phiNo[b->insts[k]->id] / 64 == g)
        feed(b->insts[k], 1ull << phiNo[b->insts[k]->id] % 64);
  for (u32 n = po.n; n--;)
    for (u32 k = outerLoop[po[n]->id] < 0 ? 0 : po[n]->insts.n; k--;)
      if (po[n]->insts[k]->op != Op::Phi)
        feed(po[n]->insts[k], w[po[n]->insts[k]->id]);
  return w;
}

// x in y out x in z as x in (y out z) among the leaves of an out tree
RIVR_NOINLINE bool Opt::factor(Op out, Vec<Inst*>& ls, Block* b, u32& j, const Loc& loc) {
  bool any = false;
  for (u32 p = 0; p < ls.n; p++)
    for (u32 q = p + 1; q < ls.n && distributes(ls[p]->op, out); q++) {
      Inst *x = ls[p], *y = ls[q];
      if (x->op != y->op || x->ty != IT_W || y->ty != IT_W || !distributes(x->op, out) || irRealUsers(x, 2) != 1 || irRealUsers(y, 2) != 1)
        continue;
      for (u32 s = 0; s < 4; s++) {
        Inst* c = x->args[s >> 1];
        if (c != y->args[s & 1])
          continue;
        Inst* t = emit(out, x->args[1 - (s >> 1)], y->args[1 - (s & 1)], b, j, loc);
        ls[p] = emit(x->op, c, t, b, j, loc);
        ls.erase(q);
        q = p;
        any = true;
        break;
      }
    }
  return any;
}

static thread_local Vec<u32> placeAt;  // place: by id, the node + 1 of an instruction in its list, all 0 between calls

// the new operations [from, to) each right after its latest operand, not before
// the tree's first: a list ordered by labels (Bender, Cole, Demaine, Farach-Colton
// and Zito, "Two Simplified Algorithms for Maintaining Order in a List", ESA 2002)
RIVR_NOINLINE void Opt::place(Block* b, u32 lo, u32 from, u32 to) {
  Vec<u32>& at = placeAt;
  struct Node {
    u32 next, prev;
    u64 label;
  };
  static thread_local Vec<Node> nd;
  const u64 U = 1ull << 62;
  u32 n = to - lo, head = n;
  nd.resize(n + 1);
  if (at.n < f->nextId)
    at.resize(f->nextId);
  nd[head] = Node{head, head, 0};
  auto link = [&](u32 a, u32 x) {
    nd[x].prev = a;
    nd[x].next = nd[a].next;
    nd[nd[a].next].prev = x;
    nd[a].next = x;
  };
  for (u32 k = 0; k < from - lo; k++) {
    nd[k].label = (k + 1) * (U / (n + 1));
    link(nd[head].prev, k);
    at[b->insts[lo + k]->id] = k + 1;
  }
  for (u32 k = from - lo; k < n; k++) {
    Inst* x = b->insts[lo + k];
    u32 a = head;
    for (Inst* y : x->args)
      if (y->id < at.n && at[y->id] && nd[at[y->id] - 1].label > nd[a].label)
        a = at[y->id] - 1;
    u64 nl = nd[a].next == head ? U : nd[nd[a].next].label;
    link(a, k);
    if (nl - nd[a].label >= 2) {
      nd[k].label = nd[a].label + (nl - nd[a].label) / 2;
    } else {
      // the smallest aligned window around a of 2^i labels holding at most 2^i / 1.5^i nodes, spread evenly
      double t = 1;
      for (u64 w = 2;; w <<= 1) {
        t *= 1.5;
        u64 base = nd[a].label & ~(w - 1);
        u32 first = k, cnt = 1;
        for (u32 p = nd[k].prev; p != head && nd[p].label >= base; p = nd[p].prev, cnt++)
          first = p;
        for (u32 q = nd[k].next; q != head && nd[q].label < base + w; q = nd[q].next)
          cnt++;
        if (cnt * t > (double)w)
          continue;
        u64 b0 = base ? base : 1, step = (base + w - b0) / cnt;  // 0 is the head's
        u32 p = first;
        for (u32 j = 0; j < cnt; j++, p = nd[p].next)
          nd[p].label = b0 + j * step;
        break;
      }
    }
    at[x->id] = k + 1;
  }
  static thread_local Vec<Inst*> old;
  old.clear();
  for (u32 k = 0; k < n; k++)
    old.push(b->insts[lo + k]);
  u32 j = lo;
  for (u32 p = nd[head].next; p != head; p = nd[p].next) {
    at[old[p]->id] = 0;
    b->insts[j++] = old[p];
  }
  trimVec(nd);
  trimVec(old);
}

// the most leaves of b[lo..k] live at once, from definition to use: the
// tree's operations (old) or a chain placed as early as its leaves allow
RIVR_NOINLINE u32 Opt::liveLeaves(const Vec<Inst*>& xs, Block* b, u32 lo, u32 k, bool chain) {
  Vec<i32>& def = scrI32;
  Vec<i32>& use = scrI32b;
  def.clear();
  use.clear();
  i32 c = -1;
  for (u32 p = 0; p < xs.n; p++) {
    i32 d = -1;
    for (u32 q = lo; q <= k; q++)
      if (b->insts[q] == xs[p])
        d = (i32)q;
    def.push(d);
  }
  for (u32 p = 0; p < xs.n; p++) {
    i32 u = -1;
    if (chain) {
      c = def[p] > c ? def[p] : c;
      u = p ? c : def[1] > def[0] ? def[1]
                                  : def[0];
    } else
      for (u32 q = lo; q <= k; q++)
        for (Inst* a : b->insts[q]->args)
          u = a == xs[p] && treeAt[b->insts[q]->id] == tree ? (i32)q : u;
    use.push(u);
  }
  u32 most = 0;
  for (i32 t : def) {
    u32 n = 0;
    for (u32 p = 0; p < xs.n; p++)
      n += def[p] >= 0 && def[p] <= t && t < use[p];
    most = n > most ? n : most;
  }
  return most;
}

// chains of an associative and commutative integer operation combine the
// earliest available operands first, constants last for immediates and addresses
bool Opt::reassociateByRank() {
  ranks();
  outerLoops();
  bool any = false;
  Vec<Inst*>&ls = scrInsts, &st = scrInsts2, &sorted = scrInsts3;
  Vec<u64>& key = scrU64;
  for (Block* b : f->blocks)
    for (u32 k = 0; k < b->insts.n; k++) {
      Inst* r = b->insts[k];
      bool fa = M->assoc && (r->op == Op::FAdd || r->op == Op::FMul) && (r->ty == IT_F32 || r->ty == IT_F64);
      if (r->dead || ((!associative(r->op) || r->ty != IT_W) && !fa) || r->args.n != 2)
        continue;
      Inst* u = nullptr;
      for (Inst* x : r->users)
        if (!x->dead && x->op != Op::DbgValue)
          u = x;
      if (u && innerOf(r, u))
        continue;
      if (!innerOf(r->args[0], r) && !innerOf(r->args[1], r)) {
        Inst *a = r->args[0], *c = r->args[1];
        if (a->op != c->op || a->ty != IT_W || c->ty != IT_W || !distributes(a->op, r->op) ||
            irRealUsers(a, 2) != 1 || irRealUsers(c, 2) != 1)
          continue;
      }
      // the leaves, in chain order when the tree is a chain
      ls.clear();
      treeAt.resize(f->nextId);
      tree++;
      bool chain = true;
      u32 ops = 0;  // the tree's operations: all in b, before r
      for (Inst* n = r; n;) {
        treeAt[n->id] = tree;
        ops++;
        bool i0 = innerOf(n->args[0], r), i1 = innerOf(n->args[1], r);
        chain &= !(i0 && i1);
        if (i0 && i1)
          break;
        if (!i0)
          ls.push(n->args[0]);
        if (!i1)
          ls.push(n->args[1]);
        n = i0 ? n->args[0] : i1 ? n->args[1]
                                 : nullptr;
      }
      if (!chain) {
        ls.clear();
        st.clear();
        st.push(r);
        tree++;
        ops = 0;
        while (st.n) {
          Inst* n = st.back();
          st.pop();
          ops += treeAt[n->id] != tree;
          treeAt[n->id] = tree;
          for (Inst* a : n->args)
            (innerOf(a, r) ? st : ls).push(a);
        }
      }
      for (u32 p = 0, q = ls.n - 1; p < q; p++, q--)
        std::swap(ls[p], ls[q]);
      if (ls.n < 2 || (ls.n == 2 && !distributes(ls[0]->op, r->op)))
        continue;
      bool phi = false, hasPhi = b->insts.n && b->insts[0]->op == Op::Phi;
      for (Inst* x : ls)
        phi |= x->op == Op::Phi;
      // r feeds the phi p in the same iteration: a recurrence adds p last. p is
      // read in r's tree or heads its block, so it dominates r and what leads
      // from r to p stays in the loops around r
      auto feedsPhi = [&](Inst* p) {
        i32 top = outerLoop[b->id];
        if (top < 0 || outerLoop[p->bb->id] != top)
          return false;
        u32 g = phiNo[p->id] / 64;
        if (g < feedBits.n && feedBits[g].n <= r->id)
          feedBits[g].clear();
        return (feeds(g)[r->id] >> phiNo[p->id] % 64 & 1) != 0;
      };
      // leaves complete at their rank, values fed by a recurrence's phis later
      // in order of their depth from those phis; the tree's height
      auto depFed = [&](auto& self, Inst* x, u32 dep) -> bool {
        if (x->op == Op::Phi)
          return feedsPhi(x);
        if (x->bb != b || !isPure(x) || dep > 16)
          return false;
        // memoized by depth: a search from deeper finds no more, one from
        // higher no less (unmemoized it is exponential in shared operands)
        u64 m = fedMemo[x->id];
        u32 no = 17, yes = 0;
        if (m >> 16 == tree) {
          no = m >> 8 & 0xff;
          yes = m & 0xff;
        }
        if (dep < yes || dep >= no)
          return dep < yes;
        bool fed = false;
        for (Inst* a : x->args)
          if (self(self, a, dep + 1)) {
            fed = true;
            break;
          }
        if (fed)
          yes = dep + 1;
        else
          no = dep;
        fedMemo[x->id] = (u64)tree << 16 | no << 8 | yes;
        return fed;
      };
      u64 late = 0, h = 0;
      for (Inst* x : ls)
        late = rankOf(x) > late ? rankOf(x) : late;
      auto isFed = [&](Inst* x) {
        if (!phi && !hasPhi)
          return false;
        if (fedMemo.n < f->nextId)
          fedMemo.resize(f->nextId);
        return depFed(depFed, x, 0);
      };
      auto at = [&](Inst* x) { return isFed(x) ? late + ls.n + (rankOf(x) & 0xffffffffu) : rankOf(x); };
      u32 lo = k;
      for (u32 left = ops - 1; left;)
        left -= treeAt[b->insts[--lo]->id] == tree;
      height.resize(f->nextId);
      for (u32 p = lo; p <= k; p++) {
        Inst* n = b->insts[p];
        if (treeAt[n->id] != tree)
          continue;
        h = 0;
        for (Inst* a : n->args) {
          u64 t = treeAt[a->id] == tree ? height[a->id] : at(a);
          h = t > h ? t : h;
        }
        height[n->id] = ++h;
      }
      u32 j = k;
      bool factored = factor(r->op, ls, b, j, r->loc);
      key.resize(f->nextId);
      for (Inst* x : ls)
        key[x->id] = isC(x) && !fa ? ~0ull : isFed(x) ? (1ull << 62) | rankOf(x)
                                                      : rankOf(x);
      sorted.clear();
      for (Inst* x : ls)
        sorted.push(x);
      msort(sorted, [&](Inst* x, Inst* y) { return key[x->id] < key[y->id]; });
      // rewritten when lower (tree height, Baer and Bovet 1968) or with fewer operations
      auto chainHeight = [&] {
        u64 g = at(sorted[0]);
        for (u32 p = 1; p < sorted.n; p++)
          g = (at(sorted[p]) > g ? at(sorted[p]) : g) + 1;
        return g;
      };
      u64 g = chainHeight();
      // a constant after the latest operand would lengthen the path through it
      // (an address keeps it, for its displacement)
      if (sorted.n >= 4 && isC(sorted.back()) && !r->ptr) {
        std::swap(sorted[sorted.n - 1], sorted[sorted.n - 2]);
        u64 early = chainHeight();
        if (early < g)
          g = early;
        else
          std::swap(sorted[sorted.n - 1], sorted[sorted.n - 2]);
      }
      if (!factored && g >= h)
        continue;
      // a recurrence's or with registers to spare; else not more leaves live
      // at once (a factored tree is already rewritten in place)
      bool rec = false, loopRec = false;
      for (Inst* x : ls)
        rec |= isFed(x);
      if (hasPhi && !rec)
        for (Inst* p : b->insts) {
          if (p->op != Op::Phi)
            break;
          if (!p->dead && feedsPhi(p)) {
            loopRec = true;
            break;
          }
        }
      if (fa && !rec)
        continue;
      if (!factored && !rec && !loopRec && M->addr.intRegs < 24 &&
          liveLeaves(sorted, b, lo, k, true) > liveLeaves(ls, b, lo, k, false))
        continue;
      Inst* acc = sorted[0];
      for (u32 p = 1; p < sorted.n; p++) {
        bool hasPtr = acc->ptr || sorted[p]->ptr || acc->op == Op::Slot || acc->op == Op::Global ||
                      sorted[p]->op == Op::Slot || sorted[p]->op == Op::Global;
        acc = emit(r->op, acc, sorted[p], b, j, r->loc);
        if (r->op == Op::Add && r->ptr && (hasPtr || p + 1 == sorted.n))
          acc->ptr = true;
        acc->noOvf = acc->ptr && r->noOvf && p + 1 == sorted.n;
      }
      replace(r, acc);
      place(b, lo, k, j);
      k = j;
      any = true;
    }
  trimVec(placeAt);
  return any;
}

// constant conditions become jumps, the other edge disappears
void Opt::foldBranch(Block* b) {
  Inst* t = b->term();
  if (t && t->op == Op::Switch) {
    foldSwitch(b, t);
    return;
  }
  if (!t || t->op != Op::CondBr)
    return;
  Inst* c = t->args[0];
  Block *keep, *drop;
  if (t->tgt[0] == t->tgt[1]) {
    keep = t->tgt[0];
    drop = t->tgt[1];
  } else if (isC(c)) {
    keep = c->imm ? t->tgt[0] : t->tgt[1];
    drop = c->imm ? t->tgt[1] : t->tgt[0];
    if (drop->isDeopt && f->callDeopts.n)
      return;
  } else {
    auto emptyTgt = [](Block* x, Block*& pred) -> Block* {
      for (u32 steps = 0; steps < 4; steps++) {
        Inst* tr = x->term();
        if (!tr || tr->op != Op::Br || tr->tgt[0] == x)
          break;
        bool empty = true;
        for (Inst* i : x->insts)
          if (!i->dead && i != tr && i->op != Op::DbgValue) {
            empty = false;
            break;
          }
        if (!empty)
          break;
        pred = x;
        x = tr->tgt[0];
      }
      return x;
    };
    Block *p0 = b, *p1 = b;
    Block *m0 = emptyTgt(t->tgt[0], p0), *m1 = emptyTgt(t->tgt[1], p1);
    if (m0 != m1)
      return;
    bool same = true;
    if (p0 != p1) {
      u32 i0 = ~0u, i1 = ~0u;
      for (u32 k = 0; k < m0->preds.n; k++) {
        if (m0->preds[k] == p0)
          i0 = k;
        if (m0->preds[k] == p1)
          i1 = k;
      }
      if (i0 == ~0u || i1 == ~0u)
        same = false;
      for (Inst* p : m0->insts) {
        if (!same || p->op != Op::Phi)
          break;
        if (!p->dead && p->args[i0] != p->args[i1])
          same = false;
      }
    }
    if (!same)
      return;
    for (Block* x : t->tgt)
      for (; x != m0; x = x->term()->tgt[0])
        passMarkers(f, x, m0);
    bool dir1 = t->tgt[1] == m1 && t->tgt[0] != m0;
    keep = dir1 ? t->tgt[1] : t->tgt[0];
    drop = dir1 ? t->tgt[0] : t->tgt[1];
  }
  removeEdge(f, b, drop);
  removeUser(c, t);
  t->args.clear();
  t->op = Op::Br;
  t->tgt[0] = keep;
  t->tgt[1] = nullptr;
  changed = true;
}

void Opt::foldBranches() {
  for (Block* b : f->blocks)
    foldBranch(b);
}

// a switch on a constant, or with one target, is a jump
RIVR_NOINLINE void Opt::foldSwitch(Block* b, Inst* t) {
  Block* keep = nullptr;
  if (isC(t->args[0]))
    keep = decided(t, t->args[0]->imm);
  else {
    bool one = true;
    for (Block* s : b->succs)
      one &= s == b->succs[0];
    if (one)
      keep = b->succs[0];
  }
  if (!keep)
    return;
  Vec<Block*> ss;
  for (Block* s : b->succs)
    ss.push(s);
  bool kept = false;
  for (Block* s : ss) {
    if (s == keep && !kept) {
      kept = true;
      continue;
    }
    removeEdge(f, b, s);
  }
  dropArgs(t);
  t->op = Op::Br;
  t->tgt[0] = keep;
  changed = true;
}

// A side may also have one store if the other side stores to the same address.
RIVR_NOINLINE static bool ifcSafe(Inst* i, Inst** st) {
  if (st && i->op == Op::Store && !i->vol && !*st && i->args[1]->ty == IT_W) {
    *st = i;
    return true;
  }
  // VFirst stays behind its guard: the branch has the sign bits it needs
  if (i->op == Op::VFirst)
    return false;
  return i->op != Op::Phi && isPure(i) && i->op != Op::Load && i->op != Op::VLoad && !isVecTy(i->ty) &&
         i->op != Op::DivS && i->op != Op::DivU && i->op != Op::RemS && i->op != Op::RemU;
}

static RIVR_NOINLINE bool ifcScanSide(Block* s, Inst* t, u32& cost, Inst** st) {
  for (Inst* i : s->insts) {
    if (i->dead || i == t || i->op == Op::DbgValue || Opt::isC(i))
      continue;
    if (!ifcSafe(i, st) || ++cost > Opt::IFC_MAX)
      return false;
  }
  return true;
}

static RIVR_NOINLINE bool ifcSideStore(Block* s, Block* B, Block* J, u32& cost, Inst*& st) {
  Inst* t = s->term();
  if (s->preds.n != 1 || s->preds[0] != B || !t || t->op != Op::Br || t->tgt[0] != J)
    return false;
  return ifcScanSide(s, t, cost, &st);
}

static RIVR_NOINLINE bool ifcRetSide(Block* s, Block* B, u32& cost, bool& hoistIt, Inst*& val) {
  Inst* t = s->term();
  if (!t)
    return false;
  Block* pred = B;
  if (t->op == Op::Br && s->preds.n == 1 && s->preds[0] == B) {
    for (Inst* i : s->insts)
      if (!i->dead && i != t && i->op != Op::DbgValue)
        return false;
    pred = s;
    s = t->tgt[0];
    t = s->term();
    if (!t)
      return false;
  }
  if (t->op != Op::Ret || t->imm == RET_NEVER || t->args.n != 1 ||
      (t->args[0]->ty != IT_W && t->args[0]->ty != IT_F32 && t->args[0]->ty != IT_F64))
    return false;
  if (pred == B && s->preds.n == 1 && s->preds[0] == B) {
    if (!ifcScanSide(s, t, cost, nullptr))
      return false;
    hoistIt = true;
    val = t->args[0];
    return true;
  }
  u32 k = 0;
  while (k < s->preds.n && s->preds[k] != pred)
    k++;
  if (k == s->preds.n)
    return false;
  for (Inst* i : s->insts)
    if (!i->dead && i != t && i->op != Op::Phi && i->op != Op::DbgValue)
      return false;
  Inst* r = t->args[0];
  val = r->op == Op::Phi && r->bb == s ? r->args[k] : r;
  if (val->bb == s)
    return false;
  hoistIt = false;
  return true;
}

static bool ifcFMinMax(const IRModule& M, Inst* c, u8 ty, Inst* a0, Inst* a1, u8& mode) {
  if ((ty != IT_F32 && ty != IT_F64) || c->op != Op::FLt ||
      !((a0 == c->args[0] && a1 == c->args[1]) || (a0 == c->args[1] && a1 == c->args[0])))
    return false;
  if (hasFMinMax(M, FMM_ORD)) {
    mode = FMM_ORD;
    return true;
  }
  Op op = a0 == c->args[0] ? Op::FMin : Op::FMax;
  if (hasFMinMax(M, FMM_NUM) && (M.fast || isSafeFMinMaxNumConst(op, a1))) {
    mode = FMM_NUM;
    return true;
  }
  if (M.fast && hasFMinMax(M, FMM_IEEE)) {
    mode = FMM_IEEE;
    return true;
  }
  return false;
}

static bool ifcFSel(const Opt& o, u8 ty) {
  return (ty == IT_F32 || ty == IT_F64) && (o.M->features & FT_FSELECT) && (o.postVec || o.lean());
}

RIVR_NOINLINE bool Opt::side(Block* s, Block* B, Block* J, u32& cost) {
  Inst* t = s->term();
  if (s->preds.n != 1 || s->preds[0] != B || !t || t->op != Op::Br || t->tgt[0] != J)
    return false;
  return ifcScanSide(s, t, cost, nullptr);
}

RIVR_NOINLINE void Opt::hoist(Block* s, Block* B) {
  for (Inst* i : s->insts) {
    if (i->dead || i == s->term())
      continue;
    // markers of one path describe values the other does not have
    if (i->op == Op::DbgValue)
      dropArgs(i);
    i->bb = B;
    B->insts.insert(B->insts.n - 1, i);
  }
  Inst* st = s->term();
  s->insts.clear();
  s->insts.push(st);
}

// Count serial selects, not independent ones. The side checks before
// this walk limit it to IFC_MAX pure instructions without phis.
static RIVR_NOINLINE u32 selectDepth(Block* side, Inst* v) {
  if (v->bb != side || v->op == Op::Const)
    return 0;
  u32 d = 0;
  for (Inst* a : v->args)
    d = std::max(d, selectDepth(side, a));
  return d + (v->op == Op::Select);
}

// x is the address of an access (plus a constant)
static RIVR_NOINLINE bool dereferenced(Inst* x) {
  for (Inst* u : x->users) {
    if (u->dead)
      continue;
    if ((u->op == Op::Load || u->op == Op::Store) && u->args[0] == x)
      return true;
    if (u->op == Op::Add && u->args[0] == x && u->args[1]->op == Op::Const)
      for (Inst* w : u->users)
        if (!w->dead && (w->op == Op::Load || w->op == Op::Store) && w->args[0] == u)
          return true;
  }
  return false;
}

// a sum of x, or a select of it: what passes a carried value on
static bool ifcPasses(Inst* u, Inst* x) {
  return u->op == Op::Add || u->op == Op::Sub || u->op == Op::FAdd || u->op == Op::FSub || u->op == Op::SExt || u->op == Op::ZExt ||
         (u->op == Op::Select && u->args[0] != x);
}

// the operations that pass one of phis on to x, itself counted; 0: none does
static RIVR_NOINLINE u32 ifcDepth(Inst* x, const Vec<Inst*>& phis, u32& budget) {
  for (Inst* h : phis)
    if (x == h)
      return 1;
  if (x->op == Op::Phi || !budget)
    return 0;
  budget--;
  u32 r = 0;
  for (Inst* a : x->args)
    if (ifcPasses(x, a))
      if (u32 d = ifcDepth(a, phis, budget))
        r = std::max(r, d + 1);
  return r;
}

// the select is an operation of value ranges: a minimum, maximum, absolute
// value or absolute difference (the differences both ways, as extended)
static bool ifcIdiom(Inst* c, Inst* a0, Inst* a1) {
  if (!isCmp(c->op) || c->op == Op::Eq || c->op == Op::Ne || c->imm)
    return false;
  Inst *x = c->args[0], *y = c->args[1];
  auto neg = [](Inst* n, Inst* v) { return (n->op == Op::Neg && n->args[0] == v) || (n->op == Op::Sub && Opt::isK(n->args[0], 0) && n->args[1] == v); };
  auto diff = [](Inst* d, Inst* p, Inst* q) {
    while (d->op == Op::SExt || d->op == Op::ZExt)
      d = d->args[0];
    return d->op == Op::Sub && d->args[0] == p && d->args[1] == q;
  };
  return (a0 == x && a1 == y) || (a0 == y && a1 == x) || (Opt::isK(y, 0) && ((a1 == x && neg(a0, x)) || (a0 == x && neg(a1, x)))) ||
         (Opt::isK(x, 0) && ((a0 == y && neg(a1, y)) || (a1 == y && neg(a0, y)))) || (diff(a0, x, y) && diff(a1, y, x)) ||
         (diff(a0, y, x) && diff(a1, x, y));
}

// a side's operations that selects run where its branch would not: not the
// extensions, which narrow arithmetic drops from selects (not from phis)
static u32 ifcWork(Block* s) {
  u32 n = 0;
  for (Inst* i : s->insts)
    n += !i->dead && i->op != Op::Br && i->op != Op::Ret && i->op != Op::Store && i->op != Op::DbgValue && i->op != Op::SExt &&
         i->op != Op::ZExt && !Opt::isC(i);
  return n;
}

// k with a select of a0 and a1 under c: nothing for a truth value and a constant (a logic operation),
// one operation with the target's select or as a range operation, else the mask form's
void Opt::selectOps(Inst* c, Inst* a0, Inst* a1, SelectCost& k) {
  auto bit = [](Inst* x) { return isK(x, 0) || isK(x, 1); };
  auto truth = [&](Inst* x) { return bit(x) || isCmp(x->op) || isFCmp(x->op); };
  bool idiom = ifcIdiom(c, a0, a1);
  k.range &= idiom;
  if (a0 == a1 || (a0->ty == IT_W && ((bit(a0) && truth(a1)) || (bit(a1) && truth(a0)))))
    return;
  if (a0->ty == IT_W && !(M->features & FT_SELECT) && !idiom) {
    k.ops += maskSelectOps(c, a0, a1, k.mask);
    return;
  }
  k.ops++;
}

// The cycles / 1000 that selects for J's phis add to a loop-carried cycle whose value c compares with a bound, beyond
// the loop's issue time (dependence height: Mahlke et al., "Effective compiler support for predicated execution", MICRO 1992)
RIVR_NOINLINE u32 Opt::cycleLatency(Block* J, u32 k0, u32 k1, Inst* c) {
  if (!isCmp(c->op) && !isFCmp(c->op))
    return 0;
  // the phis that sums and selects of the selects' values reach
  Vec<Inst*> phis, work;
  for (Inst* p : J->insts)
    if (!p->dead && p->op == Op::Phi && p->args[k0] != p->args[k1]) {
      phis.push(p);
      work.push(p);
    }
  u32 own = phis.n;
  auto seen = [&](Inst* u) {
    for (Inst* w : work)
      if (w == u)
        return true;
    return false;
  };
  for (u32 k = 0; k < work.n; k++)
    for (Inst* u : work[k]->users) {
      if (u->dead || (u->op != Op::Phi && !ifcPasses(u, work[k])) || seen(u))
        continue;
      if (work.n == own + IFC_WALK)
        return 0;
      work.push(u);
      if (u->op == Op::Phi)
        phis.push(u);
    }
  u32 lat = std::max<u32>(M->latAlu, 1), width = M->width ? M->width : IFC_WIDTH;
  u32 arm = 0, sel = 0, budget = IFC_WALK;
  for (u32 k = 0; k < own; k++) {
    Inst* p = phis[k];
    u32 dk = ifcDepth(p->args[k1], phis, budget);
    u32 d = std::max(ifcDepth(p->args[k0], phis, budget), dk);
    if (d) {
      arm = std::max(arm, (d - 1) * lat);
      sel = std::max(sel, isFloatTy(p->ty) ? std::max<u32>(M->latFAdd, lat) : lat);
    }
  }
  u32 d0 = ifcDepth(c->args[0], phis, budget), d1 = ifcDepth(c->args[1], phis, budget);
  if (!sel || !d0 == !d1)
    return 0;
  // an iteration's instructions per join on the cycle that it always passes
  dominators();
  loopForest();
  i32 l = innermost[J->id];
  Block* H = l < 0 ? nullptr : f->blocks[loopBlocks[(u32)l][0]];
  Vec<Block*> at;
  bool carried = false;
  for (Inst* h : phis) {
    carried |= h->bb == H;
    bool is = h->bb != H && inLoop(l, h->bb->id);
    for (u32 k = 0; is && k < H->preds.n; k++)
      is = !inLoop(l, H->preds[k]->id) || dominates(h->bb, H->preds[k]);
    for (Block* b : at)
      is &= b != h->bb;
    if (is)
      at.push(h->bb);
  }
  if (!carried)
    return 0;
  u32 joins = std::max(at.n, 1u), with = std::max(arm, (d0 + d1) * lat) + sel, n = 0;
  for (u32 k : loopBlocks[(u32)l])
    for (Inst* i : f->blocks[k]->insts) {
      if (i->op == Op::Call || i->op == Op::CallInd)
        return 0;
      n += !i->dead && i->op != Op::Phi && i->op != Op::DbgValue && i->op != Op::Br && i->op != Op::CondBr && !isC(i);
    }
  u32 issue = 1000 * n / (width * joins);
  return std::max(1000 * with, issue) - std::max(1000 * arm, issue);
}

// Selects cost less than t's branch (August, Hwu, Mahlke, "A framework for balancing control flow and predication", MICRO
// 1997): their operations, the sides' c0, c1 where not needed and lat against the mispredictions' cycles, in instructions / 1000
RIVR_NOINLINE bool Opt::selectPays(Inst* t, const SelectCost& k, u32 lat, u32 c0, u32 c1) {
  u32 p = t->aux ? t->aux - 1 : 500, q = 1000 - p;
  Inst* c = t->args[0];
  bool cmp = isCmp(c->op) || isFCmp(c->op);
  // the sign of a difference compares its values
  if (cmp && isK(c->args[1], 0) && c->args[0]->op == Op::Sub)
    c = c->args[0];
  // two values have no usual order, as a constant's or a carried value's bound have; of a profile's independent
  // outcomes a two-bit counter (Smith, "A study of branch prediction strategies", ISCA 1981) misses pq / (p^2 + q^2)
  bool var = cmp && !lat && !isC(c->args[0]) && !isC(c->args[1]);
  u32 miss = t->aux ? 1000 * p * q / (p * p + q * q) : var ? IFC_MISS_VAR
                                                           : IFC_MISS;
  u32 width = M->width ? M->width : IFC_WIDTH;
  i64 sides = k.range ? 0 : (i64)c0 * q + (i64)c1 * p;
  return 1000 * ((i64)k.ops + k.mask - 1) + sides + (i64)lat * width <= (i64)miss * IFC_PENALTY * width;
}

void Opt::ifConvert() {
  if (f->blocks.n <= 1)
    return;
  auto expensive = [](Block* side, Inst* v, u32 cost) {
    return cost && cost + selectDepth(side, v) > IFC_MAX;
  };
  // the phis a switch decides on, itself or through further phis
  Vec<u8> switched;
  Vec<Inst*> work;
  auto decides = [&](Inst* x) {
    if (x->op == Op::Phi && !switched[x->id]) {
      switched[x->id] = 1;
      work.push(x);
    }
  };
  for (Block* b : f->blocks)
    if (Inst* t = b->term(); t && t->op == Op::Switch) {
      if (!switched.n)
        switched.assign(f->nextId, 0);
      decides(t->args[0]);
    }
  while (work.n) {
    Inst* x = work.back();
    work.pop();
    for (Inst* a : x->args)
      decides(a);
  }
  Vec<Inst*> phiVals;
  for (Block* B : f->blocks) {
    Inst* t = B->term();
    if ((B != f->blocks[0] && !B->preds.n) || !t || t->op != Op::CondBr || t->tgt[0] == t->tgt[1])
      continue;
    Block *s0 = t->tgt[0], *s1 = t->tgt[1], *J = nullptr;
    u32 cost = 0, cost1 = 0;
    bool h0 = false, h1 = false;
    Inst *j0 = s0->term(), *j1 = s1->term(), *st0 = nullptr, *st1 = nullptr;
    Inst *v0 = nullptr, *v1 = nullptr;
    if (ifcRetSide(s0, B, cost, h0, v0) && ifcRetSide(s1, B, cost1, h1, v1) && v0->ty == v1->ty) {
      Inst* c = t->args[0];
      if (v0 != v1 && ((h0 && expensive(s0, v0, cost)) || (h1 && expensive(s1, v1, cost1))))
        continue;
      u8 fmmMode = FMM_ORD;
      bool isFmm = ifcFMinMax(*M, c, v0->ty, v0, v1, fmmMode);
      bool isFSel = ifcFSel(*this, v0->ty);
      if (v0->ty == IT_W ? (M->features & FT_SELECT) : (v0 == v1 || isFmm || isFSel)) {
        SelectCost k;
        selectOps(c, v0, v1, k);
        if (v0 != v1 && !selectPays(t, k, 0, h0 ? ifcWork(s0) : 0, h1 ? ifcWork(s1) : 0))
          continue;
        if (h0)
          hoist(s0, B);
        if (h1)
          hoist(s1, B);
        Inst* r = v0;
        if (v0 != v1) {
          if (isFmm) {
            r = insertAt(B, B->insts.n - 1, v0 == c->args[0] ? Op::FMin : Op::FMax, v0->ty, t->loc, v0, v1);
            r->imm = fmmMode;
          } else
            r = insertAt(B, B->insts.n - 1, Op::Select, v0->ty, t->loc, c, v0, v1);
        }
        while (B->succs.n)
          removeEdge(f, B, B->succs[0]);
        removeUser(c, t);
        t->args.clear();
        t->op = Op::Ret;
        t->tgt[0] = t->tgt[1] = nullptr;
        addArg(t, r);
        changed = true;
        continue;
      }
    }
    cost = cost1 = 0;
    h0 = h1 = false;
    if (j0 && j1 && j0->op == Op::Br && j1->op == Op::Br && j0->tgt[0] == j1->tgt[0]) {
      J = j0->tgt[0];
      h0 = h1 = true;
      if (!ifcSideStore(s0, B, J, cost, st0) || !ifcSideStore(s1, B, J, cost1, st1))
        continue;
    } else if (j0 && j0->op == Op::Br && j0->tgt[0] == s1) {
      J = s1;
      h0 = true;
      if (!ifcSideStore(s0, B, J, cost, st0))
        continue;
    } else if (j1 && j1->op == Op::Br && j1->tgt[0] == s0) {
      J = s0;
      h1 = true;
      if (!ifcSideStore(s1, B, J, cost, st1))
        continue;
    } else {
      continue;
    }
    if (J == B || J->preds.n < 2)
      continue;
    // the last test of a chain on one value: mergeConditions joins them
    // after the vectorizer
    if (!postVec && B->preds.n == 1) {
      Inst *pt = B->preds[0]->term(), *x, *y;
      Ival s;
      if (pt->op == Op::CondBr && (pt->tgt[0] == J || pt->tgt[1] == J) && condSet(pt->args[0], x, s) &&
          condSet(t->args[0], y, s) && x == y)
        continue;
    }
    bool bothStores = st0 && st1;
    // a single conditional store overwriting an unconditional store to the same
    // address in B, or matching stores on both branches, becomes store(p, select(...))
    Inst *stSide = !bothStores ? (st0 ? st0 : st1) : nullptr, *stPrior = nullptr;
    if ((st0 && expensive(s0, st0->args[1], cost)) || (st1 && expensive(s1, st1->args[1], cost1)))
      continue;
    if (bothStores) {
      if ((M->size >= 2 && !(M->features & FT_SELECT)) || st0->args[0] != st1->args[0] || st0->size != st1->size ||
          st0->imm != st1->imm || st0->args[1]->ty != IT_W || st1->args[1]->ty != IT_W)
        continue;
    } else if (stSide) {
      if (M->size >= 2 && !(M->features & FT_SELECT))
        continue;
      for (u32 k = B->insts.n - 1; k-- > 0;) {
        Inst* i = B->insts[k];
        if (i->dead || i->op == Op::DbgValue)
          continue;
        if (i->op == Op::Store && !i->vol && i->args[0] == stSide->args[0] && i->size == stSide->size &&
            i->args[1]->ty == IT_W) {
          stPrior = i;
          break;
        }
        if (!isPure(i) || i->op == Op::Load || i->op == Op::VLoad)
          break;
      }
      if (!stPrior)
        continue;
    }
    Block *p0 = h0 ? s0 : B, *p1 = h1 ? s1 : B;
    u32 k0 = ~0u, k1 = ~0u;
    bool hasB = false;
    for (u32 k = 0; k < J->preds.n; k++) {
      if (J->preds[k] == p0)
        k0 = k;
      if (J->preds[k] == p1)
        k1 = k;
      if (J->preds[k] == B)
        hasB = true;
    }
    bool ok = k0 != ~0u && k1 != ~0u && k0 != k1 && !(h0 && h1 && hasB);
    u32 nphis = (bothStores || stPrior) ? 1u : 0u;
    Inst* c = t->args[0];
    SelectCost sc;
    if (bothStores)
      selectOps(c, st0->args[1], st1->args[1], sc);
    else if (stPrior)
      selectOps(c, (st0 ? st0 : stPrior)->args[1], (st1 ? st1 : stPrior)->args[1], sc);
    auto fminmax = [&](Inst* p, Inst* a0, Inst* a1, u8& mode) { return ifcFMinMax(*M, c, p->ty, a0, a1, mode); };
    auto fsel = [&](Inst* p) { return ifcFSel(*this, p->ty); };
    for (Inst* p : J->insts)
      if (!p->dead && p->op == Op::Phi && p->args[k0] != p->args[k1]) {
        nphis++;
        selectOps(c, p->args[k0], p->args[k1], sc);
        if ((h0 && expensive(s0, p->args[k0], cost)) || (h1 && expensive(s1, p->args[k1], cost1))) {
          ok = false;
          break;
        }
        u8 fmmMode = FMM_ORD;
        ok &= p->ty == IT_W || fminmax(p, p->args[k0], p->args[k1], fmmMode) || fsel(p);
        // of two objects, the next one followed would wait for the compare
        // and its mask operations: a predicted branch does not
        ok &= p->ty != IT_W || (M->features & FT_SELECT) || !dereferenced(p->args[k0]) || !dereferenced(p->args[k1]);
        ok &= p->id >= switched.n || !switched[p->id];
      }
    if (!ok || !nphis)
      continue;
    // on register-tight targets too many simultaneous phis cause spills
    // (especially without hardware select, where each expands to mask ops)
    if (M->addr.intRegs <= 8 && nphis > ((M->features & FT_SELECT) ? 2u : 1u))
      continue;
    u32 lat = cycleLatency(J, k0, k1, c);
    if (!selectPays(t, sc, lat, h0 ? ifcWork(s0) : 0, h1 ? ifcWork(s1) : 0))
      continue;
    Inst *stAddr = nullptr, *stV0 = nullptr, *stV1 = nullptr;
    u32 stSize = 0, stTc = 0, stAux = 0;
    i64 stImm = 0;
    Loc stLoc;
    if (bothStores) {
      stAddr = st0->args[0];
      stV0 = st0->args[1];
      stV1 = st1->args[1];
      stSize = st0->size;
      stTc = st0->tc == st1->tc ? st0->tc : (u8)TC_ANY;
      stAux = st0->aux | st1->aux;
      stImm = st0->imm;
      stLoc = st0->loc;
      kill(st0);
      kill(st1);
    } else if (stPrior) {
      stAddr = stPrior->args[0];
      stV0 = st0 ? stSide->args[1] : stPrior->args[1];
      stV1 = st0 ? stPrior->args[1] : stSide->args[1];
      stSize = stPrior->size;
      stTc = stPrior->tc == stSide->tc ? stPrior->tc : (u8)TC_ANY;
      stAux = stPrior->aux;
      stImm = stPrior->imm;
      stLoc = stPrior->loc;
      kill(stPrior);
      kill(stSide);
    }
    if (h0)
      hoist(s0, B);
    if (h1)
      hoist(s1, B);
    if (stAddr) {
      Inst* sv = stV0;
      if (stV0 != stV1)
        sv = insertAt(B, B->insts.n - 1, Op::Select, IT_W, t->loc, c, stV0, stV1);
      Inst* ns = insertAt(B, B->insts.n - 1, Op::Store, IT_VOID, stLoc);
      ns->size = stSize;
      ns->tc = stTc;
      ns->aux = stAux;
      ns->imm = stImm;
      addArg(ns, stAddr);
      addArg(ns, sv);
    }
    phiVals.clear();
    for (Inst* p : J->insts) {
      if (p->dead || p->op != Op::Phi)
        continue;
      Inst *a0 = p->args[k0], *a1 = p->args[k1], *sel = a0;
      if (a0 != a1) {
        u8 fmmMode = FMM_ORD;
        if (fminmax(p, a0, a1, fmmMode)) {
          sel = insertAt(B, B->insts.n - 1, a0 == c->args[0] ? Op::FMin : Op::FMax, p->ty, t->loc, a0, a1);
          sel->imm = fmmMode;
        } else
          sel = insertAt(B, B->insts.n - 1, Op::Select, p->ty, t->loc, c, a0, a1);
      }
      if (J->preds.n == 2)
        replace(p, sel);
      else
        phiVals.push(sel);
    }
    bool multi = J->preds.n > 2;
    // B jumps to J, the sides are left unreachable
    if (h0)
      removeEdge(f, s0, J);
    if (h1)
      removeEdge(f, s1, J);
    while (B->succs.n)
      removeEdge(f, B, B->succs[0]);
    removeUser(c, t);
    t->args.clear();
    t->op = Op::Br;
    t->tgt[0] = J;
    t->tgt[1] = nullptr;
    B->succs.push(J);
    J->preds.push(B);
    if (multi) {
      u32 vi = 0;
      for (Inst* p : J->insts)
        if (!p->dead && p->op == Op::Phi)
          addArg(p, phiVals[vi++]);
    }
    changed = true;
  }
}

// the values of x where compare c holds, x a value plus a constant; false
// for an empty set or another condition
RIVR_NOINLINE bool Opt::condSet(Inst* c, Inst*& x, Ival& s) {
  if (!isCmp(c->op) || c->imm || c->args[0]->ty != IT_W)
    return false;
  u64 m = wmask(), smin = (m >> 1) + 1, smax = m >> 1;
  bool left = isC(c->args[1]);
  if (!left && !isC(c->args[0]))
    return false;
  Inst* v = c->args[left ? 0 : 1];
  u64 k = (u64)c->args[left ? 1 : 0]->imm & m;
  switch (c->op) {
  case Op::Eq: s = Ival{k, 0}; break;
  case Op::Ne: s = Ival{(k + 1) & m, m - 1}; break;
  case Op::LtU:
    if (left ? !k : k == m)
      return false;
    s = left ? Ival{0, k - 1} : Ival{(k + 1) & m, m - k - 1};
    break;
  case Op::LeU: s = left ? Ival{0, k} : Ival{k, m - k}; break;
  case Op::LtS:
    if (left ? k == smin : k == smax)
      return false;
    s = left ? Ival{smin, (k - 1 - smin) & m} : Ival{(k + 1) & m, (smax - k - 1) & m};
    break;
  case Op::LeS: s = left ? Ival{smin, (k - smin) & m} : Ival{k, (smax - k) & m}; break;
  default: return false;
  }
  // x + k2 in s: x in s - k2
  x = v;
  if (v->op == Op::Add && isC(v->args[1]) && v->args[1]->ty == IT_W) {
    x = v->args[0];
    s.lo = (s.lo - (u64)v->args[1]->imm) & m;
  }
  return true;
}

Opt::Ival Opt::complement(Ival s) {
  u64 m = wmask();
  return Ival{(s.lo + s.len + 1) & m, m - s.len - 1};
}

// a ∪ b as one interval (len m: all values); false if they are apart
RIVR_NOINLINE bool Opt::unite(Ival a, Ival b, Ival& u) {
  u64 m = wmask();
  for (u32 k = 0; k < 2; k++, std::swap(a, b)) {
    u64 d = (b.lo - a.lo) & m;
    if (a.len != m && d > a.len + 1)
      continue;
    // b's end as an offset from a.lo, at most m
    u64 e = b.len > m - d ? m : d + b.len;
    u = Ival{a.lo, e > a.len ? e : a.len};
    return true;
  }
  return false;
}

// x in s as a compare before at
RIVR_NOINLINE Inst* Opt::inSet(Inst* at, Inst* x, Ival s) {
  u64 m = wmask();
  auto k = [&](u64 v) { return wordBefore(at, v); };
  auto op = [&](Op o, Inst* a, Inst* b) { return opBefore(at, o, a, b); };
  if (!s.len)
    return op(Op::Eq, x, k(s.lo));
  if (!s.lo)
    return op(Op::LeU, x, k(s.len));
  if (s.lo + s.len == m)
    return op(Op::LeU, k(s.lo), x);
  Inst* _h0 = k(s.len);
  return op(Op::LeU, op(Op::Add, x, k(0 - s.lo)), _h0);
}

RIVR_NOINLINE void Opt::toRanges(Ival s, Vec<Range>& r) {
  u64 m = wmask();
  r.clear();
  if (s.len == m) {
    r.push(Range{0, m});
    return;
  }
  u64 hi = (s.lo + s.len) & m;
  if (hi >= s.lo)
    r.push(Range{s.lo, hi});
  else {
    r.push(Range{0, hi});
    r.push(Range{s.lo, m});
  }
}

RIVR_NOINLINE void Opt::uniteRanges(Vec<Range>& a, const Vec<Range>& b) {
  for (const Range& x : b)
    a.push(x);
  msort(a, [](const Range& x, const Range& y) { return x.lo < y.lo; });
  u32 k = 0;
  for (u32 i = 0; i < a.n; i++) {
    if (k && (a[k - 1].hi == wmask() || a[i].lo <= a[k - 1].hi + 1)) {
      if (a[i].hi > a[k - 1].hi)
        a[k - 1].hi = a[i].hi;
    } else
      a[k++] = a[i];
  }
  a.resize(k);
}

RIVR_NOINLINE void Opt::complementRanges(const Vec<Range>& a, Vec<Range>& c) {
  u64 m = wmask(), next = 0;
  c.clear();
  for (const Range& x : a) {
    if (x.lo > next)
      c.push(Range{next, x.lo - 1});
    if (x.hi == m)
      return;
    next = x.hi + 1;
  }
  c.push(Range{next, m});
}

// the set as one wrapped interval
RIVR_NOINLINE bool Opt::asIval(const Vec<Range>& r, Ival& s) {
  u64 m = wmask();
  if (r.n == 1) {
    s = Ival{r[0].lo, r[0].hi - r[0].lo};
    return true;
  }
  if (r.n == 2 && !r[0].lo && r[1].hi == m) {
    s = Ival{r[1].lo, (r[0].hi - r[1].lo) & m};
    return true;
  }
  return false;
}

Inst* Opt::opBefore(Inst* at, Op o, Inst* a, Inst* b) {
  return insertAt(at->bb, indexOf(at->bb, at), o, IT_W, at->loc, a, b);
}

Inst* Opt::wordBefore(Inst* at, u64 v) {
  return entryConst(f, at, canonW((i64)(v & wmask()), M->wordBits), IT_W);
}

// the set as such tests: intervals (one wrapping around the end), pairs
RIVR_NOINLINE void Opt::testsOf(const Vec<Range>& r, Vec<Test>& t) {
  u64 m = wmask();
  t.clear();
  u32 from = 0, to = r.n;
  if (r.n >= 2 && !r[0].lo && r[r.n - 1].hi == m) {
    t.push(Test{Ival{r[r.n - 1].lo, (r[0].hi - r[r.n - 1].lo) & m}, 0});
    from = 1;
    to = r.n - 1;
  }
  for (u32 k = from; k < to; k++) {
    if (k + 1 < to && r[k].lo == r[k].hi && r[k + 1].lo == r[k + 1].hi) {
      u64 d = r[k + 1].lo - r[k].lo;
      if (!(d & (d - 1))) {
        t.push(Test{Ival{r[k].lo, 0}, d});
        k++;
        continue;
      }
    }
    t.push(Test{Ival{r[k].lo, r[k].hi - r[k].lo}, 0});
  }
}

// the set lies within a word's bits
bool Opt::masked(const Vec<Range>& r) { return r.n && r[r.n - 1].hi - r[0].lo < M->wordBits; }

// x in such a set, before at: one bit of a mask
RIVR_NOINLINE Inst* Opt::inMask(Inst* at, Inst* x, const Vec<Range>& r) {
  u64 bits = 0, lo = r[r.n - 1].hi < M->wordBits ? 0 : r[0].lo;
  for (const Range& e : r)
    bits |= lowMask((u32)(e.hi - e.lo) + 1) << (e.lo - lo);
  Inst* y = lo ? opBefore(at, Op::Add, x, wordBefore(at, 0 - lo)) : x;
  Inst* bit = opBefore(at, Op::ShrL, wordBefore(at, bits), y);
  return opBefore(at, Op::And, opBefore(at, Op::LtU, y, wordBefore(at, M->wordBits)), bit);
}

// one test before at: an interval, or a pair
// (x - lo) & ~d == 0, x & ~d == lo where lo lacks d; x has the bits m
RIVR_NOINLINE Inst* Opt::emitTest(Inst* at, Inst* x, const Test& te, u64 m) {
  if (!te.d)
    return inSet(at, x, te.iv);
  u64 lo = te.iv.lo, d = te.d;
  Inst* v = x;
  if (lo & d) {
    v = opBefore(at, Op::Add, x, wordBefore(at, 0 - lo));
    lo = 0;
  }
  // the mask within x's bits, which lanes of its width hold
  m = te.iv.lo + d <= m ? m : wmask();
  Inst* _h0 = wordBefore(at, lo);
  return opBefore(at, Op::Eq, opBefore(at, Op::And, v, wordBefore(at, m & ~d)), _h0);
}

// The values of x where the 0 or 1 of c holds, c an expression of compares
// of x with constants, each used once; n counts them.
RIVR_NOINLINE bool Opt::setOf(Inst* c, Inst*& x, Vec<Range>& r, u32& n, u32 depth) {
  r.clear();
  if (isC(c)) {
    if (c->imm == 1)
      r.push(Range{0, wmask()});
    return (u64)c->imm <= 1;
  }
  if (!depth || c->ty != IT_W || (n && irRealUsers(c, 2) != 1))
    return false;
  if (isCmp(c->op)) {
    Inst* v;
    Ival s;
    if (!condSet(c, v, s) || isC(v))
      return false;
    // a pair, as emitTest makes it
    u64 d = v->op == Op::And && isC(v->args[1]) ? ~(u64)v->args[1]->imm & wmask() : 0, m = wmask();
    if (d && !isPow2(d)) {
      m = bounds(v->args[0]->op == Op::Add && isC(v->args[0]->args[1]) ? v->args[0]->args[0] : v->args[0]).uMask();
      d = (u64)v->args[1]->imm & ~m ? 0 : d & m;
    }
    bool pair = d && isPow2(d) && (c->op == Op::Eq || c->op == Op::Ne) && v == c->args[0];
    if (pair) {
      if (c->op == Op::Ne)
        s = complement(s);
      if (s.lo & d)
        return false;
      v = v->args[0];
      if (v->op == Op::Add && isC(v->args[1])) {
        s.lo -= (u64)v->args[1]->imm;
        v = v->args[0];
      }
      s.lo &= m;
    }
    if (x && x != v)
      return false;
    x = v;
    n++;
    toRanges(s, r);
    if (pair) {
      Vec<Range> q;
      toRanges(Ival{(s.lo + d) & m, 0}, q);
      uniteRanges(r, q);
      if (c->op == Op::Ne) {
        complementRanges(r, q);
        r = std::move(q);
      }
    }
    return true;
  }
  bool sel = c->op == Op::Select;
  if (!sel && c->op != Op::And && c->op != Op::Or && !(c->op == Op::Xor && isK(c->args[1], 1)))
    return false;
  n += !n;  // the root's users keep its value
  Vec<Range> a, b, q;
  u32 leaves = 0;
  auto part = [&](Inst* v, Vec<Range>& to) {
    u32 k = 1;
    bool ok = setOf(v, x, to, k, depth - 1);
    leaves += k - 1;
    return ok;
  };
  if (!part(c->args[0], a) || !part(c->args[1], b))
    return false;
  // the complement of a & b, or of a | b's parts
  auto both = [&](const Vec<Range>& u, const Vec<Range>& v, Vec<Range>& to) {
    Vec<Range> nv;
    complementRanges(u, to);
    complementRanges(v, nv);
    uniteRanges(to, nv);
    complementRanges(to, nv);
    to = std::move(nv);
  };
  if (c->op == Op::Xor) {
    complementRanges(a, r);
  } else if (c->op == Op::Or) {
    uniteRanges(a, b);
    r = std::move(a);
  } else {
    both(a, b, r);
    if (sel) {
      if (!part(c->args[2], b))
        return false;
      complementRanges(a, q);
      both(q, b, a);
      uniteRanges(r, a);
    }
  }
  n += leaves;
  return true;
}

// c, inverted for neg, as (x & m) == k, a sign as x's top bit
RIVR_NOINLINE bool Opt::maskTest(Inst* c, bool neg, MaskTest& t) {
  if (((c->op == Op::LtS && isK(c->args[1], 0)) || (c->op == Op::LeS && isK(c->args[0], 0))) && !c->ptr && c->args[0]->ty == IT_W) {
    bool lt = c->op == Op::LtS;
    t = MaskTest{c->args[!lt], 1, lt != neg, c->imm ? (u32)c->imm : M->wordBits};
    return !isC(t.x);
  }
  if ((c->op != Op::Eq && c->op != Op::Ne) || c->imm || c->ptr || c->args[0]->ty != IT_W || !isC(c->args[1]) || isC(c->args[0]))
    return false;
  t = MaskTest{c->args[0], wmask(), (u64)c->args[1]->imm & wmask(), 0};
  if (t.x->op == Op::And && isC(t.x->args[1])) {
    t.m = (u64)t.x->args[1]->imm & wmask();
    t.x = t.x->args[0];
  }
  if ((c->op == Op::Eq) == neg) {
    if (!isPow2(t.m) || (t.k && t.k != t.m))
      return false;
    t.k ^= t.m;
  }
  return !(t.k & ~t.m);
}

// a and b as one test: of the same value, both of zero, or of one bit set
RIVR_NOINLINE bool Opt::joinMasks(const MaskTest& a, const MaskTest& b) {
  return a.sign == b.sign && ((a.x == b.x && !a.sign) || (a.k == b.k && a.m == b.m && (!a.k || a.k == a.m)));
}

// both of them before at, inverted for neg
RIVR_NOINLINE Inst* Opt::emitMasks(Inst* at, const MaskTest& a, const MaskTest& b, bool neg) {
  if (a.x == b.x && ((a.k ^ b.k) & a.m & b.m))
    return wordBefore(at, neg);
  u64 m = a.m | b.m;
  Inst* v = a.x == b.x ? a.x : opBefore(at, a.k ? Op::And : Op::Or, a.x, b.x);
  if (a.sign) {
    Inst* z = wordBefore(at, 0);
    v = (a.k != 0) != neg ? opBefore(at, Op::LtS, v, z) : opBefore(at, Op::LeS, z, v);
    v->imm = a.sign == M->wordBits ? 0 : a.sign;
    return v;
  }
  if (m != wmask())
    v = opBefore(at, Op::And, v, wordBefore(at, m));
  return opBefore(at, neg ? Op::Ne : Op::Eq, v, wordBefore(at, a.k | b.k));
}

// A 0 or 1 made of compares (a select, and, or): fewer tests of the set
// where all are of one value, one mask test for two of bits or of zero.
RIVR_NOINLINE bool Opt::joinTests(Inst* i) {
  auto truth = [](Inst* c) { return isCmp(c->op) || c->op == Op::Select || c->op == Op::And || c->op == Op::Or || c->op == Op::Xor || isC(c); };
  if (!postVec)  // lanes compute the compares themselves
    return false;
  Inst *c = i->args[0], *d = i->args[1];
  bool sel = i->op == Op::Select, neg = false, any = i->op == Op::Or;
  if (i->ty != IT_W || c->ty != IT_W || !truth(c) || !truth(d) || (sel && !truth(i->args[2])) || (isC(c) || (!sel && isC(d))))
    return false;
  if (!bounds(i).isBool())
    return false;
  constexpr u32 DEPTH = 8;
  Inst* x = nullptr;
  Vec<Range> r, q;
  u32 n = 0;
  if (setOf(i, x, r, n, DEPTH) && x) {
    n--;
    if (!r.n || (r[0].lo == 0 && r[0].hi == wmask())) {
      replace(i, wordBefore(i, r.n));
      return true;
    }
    Vec<Test> ts, tn;
    complementRanges(r, q);
    testsOf(r, ts);
    testsOf(q, tn);
    bool in = ts.n <= tn.n;
    Vec<Test>& t = in ? ts : tn;
    u64 m = bounds(x).uMask();
    if (t.n < n) {
      Inst* v = nullptr;
      for (Test& te : t) {
        // where the complement's tests are fewer, none of them holds
        Inst* w = in || te.d ? emitTest(i, x, te, m) : inSet(i, x, complement(te.iv));
        if (!in && te.d)
          w->op = Op::Ne;
        v = v ? opBefore(i, in ? Op::Or : Op::And, v, w) : w;
      }
      replace(i, v);
      return true;
    }
    // several tests within a word's bits: one bit of a mask
    in = masked(r);
    Vec<Range>& s = in ? r : q;
    if (t.n > 2 && masked(s)) {
      Inst* v = inMask(i, x, s);
      replace(i, in ? v : opBefore(i, Op::Xor, v, wordBefore(i, 1)));
      return true;
    }
    return false;
  }
  if (sel) {
    // c & d, c | e, !c & e, !c | d
    Inst* e = i->args[2];
    if (!isC(d) && !isC(e))
      return false;
    Inst* k = isC(d) ? d : e;
    any = k->imm;
    neg = (k == d) != any;
    d = k == d ? e : d;
    if (isC(d))
      return false;
  }
  MaskTest a, b;
  if (irRealUsers(c, 2) != 1 || irRealUsers(d, 2) != 1 || !maskTest(c, neg != any, a) || !maskTest(d, any, b) || !joinMasks(a, b))
    return false;
  replace(i, emitMasks(i, a, b, any));
  return true;
}

// A chain of branches on compares of x with constants, each to O or to
// the next, the last one to F: x reaches O for the union of the sets. The
// set or its complement, whichever needs fewer, is tested one interval
// per branch (c >= '0' && c <= '9' one, st == 3 || st == 0 || st == 1
// two); the prefix of the chain that saves the most branches. After the
// vectorizer: peeling and lanes want the single compares.
void Opt::mergeConditions() {
  if (f->blocks.n <= 1 || !postVec)
    return;
  u64 m = wmask();
  constexpr u32 DEPTH = 4;
  auto ownUse = [](Inst* i, Block* b) {
    for (Inst* u : i->users)
      if (u->op != Op::DbgValue && u->bb != b)
        return false;
    return true;
  };
  struct MergeScratch {
    Vec<Block*> chain, finals;
    Vec<Vec<Range>> sets;
    Vec<Range> q, cur, neg;
    Vec<Test> ts, tn;
  };
  static thread_local MergeScratch sc;
  Vec<Block*>&chain = sc.chain, &finals = sc.finals;
  Vec<Vec<Range>>& sets = sc.sets;
  Vec<Range>&q = sc.q, &cur = sc.cur, &neg = sc.neg;
  Vec<Test>&ts = sc.ts, &tn = sc.tn;
  for (u32 ai = 0; ai < f->blocks.n; ai++) {
    Block* A = f->blocks[ai];
    Inst* ta = A->term();
    // blocks a merge left without a way in keep their branches until cleanup
    if ((A != f->blocks[0] && !A->preds.n) || !ta || ta->op != Op::CondBr || ta->tgt[0] == ta->tgt[1])
      continue;
    for (u32 bi = 0; bi < 2; bi++) {
      Block* O = ta->tgt[1 - bi];
      Block* b0 = ta->tgt[bi];
      Inst* tb0 = b0->term();
      if (b0 == A || b0->preds.n != 1 || b0->preds[0] != A || !tb0 || tb0->op != Op::CondBr ||
          tb0->tgt[0] == tb0->tgt[1] || (tb0->tgt[0] != O && tb0->tgt[1] != O))
        continue;
      Inst* x = nullptr;
      u32 terms = 0;
      if (!setOf(ta->args[0], x, cur, terms, DEPTH) || !x || !cur.n || (!cur[0].lo && cur[0].hi == m))
        continue;
      if (bi == 0) {
        complementRanges(cur, neg);
        std::swap(cur, neg);
      }
      u32 ka = 0;
      while (ka < O->preds.n && O->preds[ka] != A)
        ka++;
      if (ka == O->preds.n)
        continue;
      chain.clear();
      finals.clear();
      sets.clear();
      for (Block *prev = A, *b = ta->tgt[bi];;) {
        Inst* tb = b->term();
        if (b == A || b->preds.n != 1 || b->preds[0] != prev || !tb || tb->op != Op::CondBr || tb->tgt[0] == tb->tgt[1])
          break;
        u32 oi = tb->tgt[0] == O ? 0 : tb->tgt[1] == O ? 1
                                                       : 2;
        if (oi == 2)
          break;
        Block* F = tb->tgt[1 - oi];
        bool dup = F == b || F == A;
        for (Block* c : chain)
          dup |= F == c;
        Inst* c2 = tb->args[0];
        u32 uses = 0;
        for (Inst* u2 : c2->users)
          uses += u2->op != Op::DbgValue;
        bool only = !dup && c2->bb == b && uses == 1;
        for (Inst* i : b->insts)
          only &= i->dead || i == tb || i == c2 || isC(i) || i->op == Op::DbgValue ||
                  (isPure(i) && i->ty == IT_W && irRealUsers(i, 2) == 1 && ownUse(i, b));
        terms = 0;
        if (!only || !setOf(c2, x, q, terms, DEPTH) || !terms || !q.n || (!q[0].lo && q[0].hi == m))
          break;
        // O's phis take the same value from A and from b
        u32 kb = 0;
        while (O->preds[kb] != b)
          kb++;
        bool same = true;
        for (Inst* i : O->insts)
          if (!i->dead && i->op == Op::Phi)
            same &= i->args[ka] == i->args[kb];
        if (!same)
          break;
        if (oi == 1) {
          complementRanges(q, neg);
          std::swap(q, neg);
        }
        uniteRanges(cur, q);
        chain.push(b);
        finals.push(F);
        sets.add();
        for (Range& r : cur)
          sets.back().push(r);
        prev = b;
        b = F;
      }
      // the prefix saving the most branches (n + 1 compares before)
      u32 best = 0, saved = 0;
      bool toO = true;
      for (u32 n = chain.n; n > 0; n--) {
        if (sets[n - 1].n == 1 && sets[n - 1][0].lo == 0 && sets[n - 1][0].hi == m)
          continue;
        complementRanges(sets[n - 1], neg);
        testsOf(sets[n - 1], ts);
        testsOf(neg, tn);
        u32 k = ts.n < tn.n ? ts.n : tn.n;
        if (k > 2 && (masked(sets[n - 1]) || masked(neg)))
          k = 2;
        if (k < n + 1 && n + 1 - k > saved) {
          saved = n + 1 - k;
          best = n;
        }
      }
      if (!best)
        continue;
      u32 n = best;
      u64 mx = bounds(x).uMask();  // (not among half changed edges)
      complementRanges(sets[n - 1], neg);
      testsOf(sets[n - 1], ts);
      testsOf(neg, tn);
      // fewer tests; of one interval each, the shorter (as before)
      toO = ts.n < tn.n;
      if (ts.n == tn.n) {
        toO = true;
        if (ts.n == 1 && !ts[0].d && !tn[0].d)
          toO = !(tn[0].iv.len < ts[0].iv.len || (tn[0].iv.len == ts[0].iv.len && tn[0].iv.lo < ts[0].iv.lo));
      }
      bool mask = ts.n > 2 && tn.n > 2 && (masked(sets[n - 1]) || masked(neg));
      if (mask)
        toO = masked(sets[n - 1]);
      Vec<Test>& tests = toO ? ts : tn;
      if (mask)
        tests.resize(1);
      Block *F = finals[n - 1], *last = chain[n - 1];
      Block *T = toO ? O : F, *E = toO ? F : O;
      // what T and E's phis take: O's from A, F's from the last block
      // (its constants made in A)
      u32 kf = 0;
      while (F->preds[kf] != last)
        kf++;
      // constants of the chain that value numbering shares with other blocks move to A
      for (u32 k = 0; k < n; k++)
        for (u32 j = chain[k]->insts.n; j-- > 0;) {
          Inst* i = chain[k]->insts[j];
          bool out = false;
          for (Inst* u : i->users)
            out |= !i->dead && isC(i) && u->op != Op::DbgValue && u->bb != chain[k];
          if (!out)
            continue;
          chain[k]->insts.erase(j);
          A->insts.insert(indexOf(A, ta), i);
          i->bb = A;
        }
      Vec<Inst*> vo, vf;
      for (Inst* i : O->insts)
        if (!i->dead && i->op == Op::Phi)
          vo.push(i->args[ka]);
      for (Inst* i : F->insts)
        if (!i->dead && i->op == Op::Phi) {
          Inst* v = i->args[kf];
          vf.push(v->bb == last ? entryConst(f, ta, v->imm, v->ty) : v);
        }
      Vec<Inst*>&vt = toO ? vo : vf, &ve = toO ? vf : vo;
      // the chain is left without a way in
      for (u32 k = 0; k < n; k++) {
        passMarkers(f, chain[k], A, true);
        for (Inst* i : chain[k]->insts)
          if (!i->dead && i->op == Op::DbgValue)
            kill(i);
      }
      for (u32 k = 0; k < n; k++)
        removeEdge(f, chain[k], O);
      removeEdge(f, last, F);
      for (u32 k = n; k-- > 1;)
        removeEdge(f, chain[k - 1], chain[k]);
      removeEdge(f, A, chain[0]);
      removeEdge(f, A, O);
      removeUser(ta->args[0], ta);
      ta->args.clear();
      // a block per test: to T where it holds, else on to the next, the
      // last one to E
      auto edge = [&](Block* from, Block* to, Vec<Inst*>& vals) {
        from->succs.push(to);
        to->preds.push(from);
        u32 j = 0;
        for (Inst* i : to->insts)
          if (!i->dead && i->op == Op::Phi)
            addArg(i, vals[j++]);
      };
      Block* b = A;
      for (u32 k = 0; k < tests.n; k++) {
        Inst* t = b->term();
        Inst* c = mask ? inMask(t, x, toO ? sets[n - 1] : neg) : emitTest(t, x, tests[k], mx);
        addArg(t, c);
        t->tgt[0] = T;
        edge(b, T, vt);
        if (k + 1 == tests.n) {
          t->tgt[1] = E;
          edge(b, E, ve);
          break;
        }
        Block* nb = blockAfter(b);
        f->emitEnd(nb, Op::CondBr, IT_VOID, ta->loc);
        t->tgt[1] = nb;
        b->succs.push(nb);
        nb->preds.push(b);
        b = nb;
      }
      changed = true;
      break;
    }
  }
  trimVec(chain);
  trimVec(finals);
  trimNestedVec(sets);
  trimVec(q);
  trimVec(cur);
  trimVec(neg);
  trimVec(ts);
  trimVec(tn);
}

// a block ending in a jump to its only successor, which has no other
// predecessor, takes over that successor's instructions
void Opt::mergeBlocks() {
  if (f->blocks.n <= 1)
    return;
  Vec<u8> trapTgt;
  if (f->hasTraps) {
    trapTgt.assign(f->blocks.n, 0);
    for (Block* b : f->blocks)
      for (Inst* i : b->insts)
        if (!i->dead && (i->op == Op::LoadTrap || i->op == Op::StoreTrap) && i->tgt[0])
          trapTgt[i->tgt[0]->id] = 1;
  }
  for (Block* b : f->blocks) {
    for (;;) {
      Inst* t = b->term();
      if (!t || t->op != Op::Br)
        break;
      Block* s = t->tgt[0];
      if (s == b || s == f->blocks[0] || s->preds.n != 1 || s->isEhPad || (trapTgt.n && trapTgt[s->id]) ||
          b->ehPadIdx != s->ehPadIdx || b->ehAction != s->ehAction)
        break;
      for (Inst* p : s->insts)
        if (p->op == Op::Phi && !p->dead)
          replace(p, p->args[0]);
      b->insts.pop();
      t->dead = true;
      irEpoch++;
      for (Inst* i : s->insts)
        if (!i->dead) {
          i->bb = b;
          b->insts.push(i);
        }
      s->insts.clear();
      b->succs.clear();
      for (Block* x : s->succs) {
        b->succs.push(x);
        for (Block*& p : x->preds)
          if (p == s)
            p = b;
      }
      s->succs.clear();
      s->preds.clear();
      f->cfgEpoch++;
      changed = true;
    }
  }
}

// a block of only a jump: its predecessors jump to the target directly,
// the target's phis take the block's value for each of them; only: just
// the blocks it marks (by id), into targets without phis
RIVR_NOINLINE void Opt::forward(const Vec<u8>* only) {
  if (f->blocks.n <= 1)
    return;
  for (Block* X : f->blocks) {
    Inst* t = X->term();
    if (!t || t->op != Op::Br || X == f->blocks[0] || !X->preds.n || X->isEhPad || (only && !(*only)[X->id]))
      continue;
    Block* S = t->tgt[0];
    if (S == X)
      continue;
    bool empty = true, ends = false;
    for (Inst* i : X->insts) {
      ends |= !i->dead && i->op == Op::SlotEnd;
      empty &= i->dead || i == t || i->op == Op::DbgValue || i->op == Op::SlotEnd;
    }
    if (!empty)
      continue;
    u32 xs = 0;
    while (S->preds[xs] != X)
      xs++;
    bool phis = false;
    for (Inst* i : S->insts)
      phis |= !i->dead && i->op == Op::Phi;
    if (only && phis)
      continue;
    u32 np = X->preds.n;
    for (u32 k = np; k-- > 0;) {
      Block* p = X->preds[k];
      // a predecessor of S already would need two values in S's phis
      bool already = false;
      for (Block* q : S->preds)
        already |= q == p;
      // the ends of slots move to a predecessor without other ways; one
      // with others keeps X on its edge (else the slots live to the end)
      if ((already && phis) || (ends && p->succs.n > 1))
        continue;
      for (Inst* i : X->insts)
        if (!i->dead && i->op == Op::SlotEnd)
          insertAt(p, p->insts.n - 1, Op::SlotEnd, IT_VOID, i->loc)->imm = i->imm;
      Inst* pt = p->term();
      if (pt && hasTgt(pt->op))
        for (u32 q = 0; q < countof(pt->tgt); q++)
          if (pt->tgt[q] == X) {
            pt->tgt[q] = S;
            break;
          }
      for (Block*& s : p->succs)
        if (s == X) {
          s = S;
          break;
        }
      X->preds.erase(k);
      S->preds.push(p);
      f->cfgEpoch++;
      for (Inst* i : S->insts)
        if (!i->dead && i->op == Op::Phi)
          addArg(i, i->args[xs]);
      changed = true;
    }
    if (X->preds.n != np)
      passMarkers(f, X, S);
    // unreachable now, irCleanup removes it and its phi operands
    if (!X->preds.n)
      for (Inst* i : X->insts)
        if (i->op == Op::DbgValue && !i->dead)
          kill(i);
  }
}

// after loop passes and splitCritical: collapse blocks of only phis (and
// debug/slot markers) + br S into S along unconditional incoming edges
bool Opt::collapsePhiBlocks() {
  Vec<u8> trapTgt;
  if (f->hasTraps) {
    trapTgt.assign(f->blocks.n, 0);
    for (Block* b : f->blocks)
      for (Inst* i : b->insts)
        if (!i->dead && (i->op == Op::LoadTrap || i->op == Op::StoreTrap) && i->tgt[0])
          trapTgt[i->tgt[0]->id] = 1;
  }
  bool any = false;
  for (bool again = true; again;) {
    again = false;
    for (Block* X : f->blocks) {
      Inst* t = X->term();
      if (!t || t->op != Op::Br || X == f->blocks[0] || !X->preds.n || (trapTgt.n && trapTgt[X->id]))
        continue;
      Block* S = t->tgt[0];
      if (S == X)
        continue;
      bool ok = true, hasPhi = false;
      for (Inst* i : X->insts) {
        if (i->dead || i == t || i->op == Op::DbgValue || i->op == Op::SlotEnd)
          continue;
        if (i->op == Op::Phi) {
          hasPhi = true;
          continue;
        }
        ok = false;
        break;
      }
      if (!ok || !hasPhi)
        continue;
      u32 xs = 0, xcnt = 0;
      for (u32 k = 0; k < S->preds.n; k++)
        if (S->preds[k] == X) {
          xs = k;
          xcnt++;
        }
      if (xcnt != 1)
        continue;
      for (Inst* px : X->insts) {
        if (px->dead || px->op != Op::Phi)
          continue;
        if (px->args.n != X->preds.n) {
          ok = false;
          break;
        }
        for (Inst* u : px->users) {
          if (u->dead || u->op == Op::DbgValue)
            continue;
          if (u->op != Op::Phi || u->bb != S || u->args.n != S->preds.n || u->args[xs] != px) {
            ok = false;
            break;
          }
          for (u32 j = 0; j < u->args.n; j++)
            if (j != xs && u->args[j] == px) {
              ok = false;
              break;
            }
          if (!ok)
            break;
        }
        if (!ok)
          break;
      }
      if (!ok)
        continue;
      u32 np = X->preds.n;
      for (u32 k = np; k-- > 0;) {
        Block* p = X->preds[k];
        Inst* pt = p->term();
        if (!pt || pt->op != Op::Br || p->succs.n != 1)
          continue;
        bool already = false;
        for (Block* q : S->preds)
          already |= q == p;
        if (already)
          continue;
        for (Inst* i : X->insts)
          if (!i->dead && i->op == Op::SlotEnd)
            insertAt(p, p->insts.n - 1, Op::SlotEnd, IT_VOID, i->loc)->imm = i->imm;
        pt->tgt[0] = S;
        p->succs[0] = S;
        X->preds.erase(k);
        S->preds.push(p);
        f->cfgEpoch++;
        for (Inst* i : S->insts)
          if (!i->dead && i->op == Op::Phi) {
            Inst* v = i->args[xs];
            if (v->op == Op::Phi && v->bb == X)
              v = v->args[k];
            addArg(i, v);
          }
        for (Inst* px : X->insts)
          if (!px->dead && px->op == Op::Phi) {
            removeUser(px->args[k], px);
            px->args.erase(k);
          }
        irEpoch++;
        any = again = true;
      }
      if (X->preds.n != np)
        passMarkers(f, X, S);
      if (!X->preds.n) {
        for (Inst* i : X->insts)
          if (i->op == Op::DbgValue && !i->dead)
            kill(i);
        for (Inst* i : S->insts)
          if (!i->dead && i->op == Op::Phi) {
            removeUser(i->args[xs], i);
            i->args.erase(xs);
          }
        S->preds.erase(xs);
        X->succs.clear();
        t->dead = true;
        f->cfgEpoch++;
        for (Inst* px : X->insts)
          if (!px->dead && px->op == Op::Phi)
            kill(px);
      }
    }
  }
  return any;
}

RIVR_NOINLINE void Opt::dominators() {
  if (domEpoch == f->cfgEpoch && rpo.n && idom.n == f->blocks.n && rpo.p == f->rpo.p && idom.p == f->domIdom.p &&
      domIn.p == f->domIn.p && domOut.p == f->domOut.p)
    return;
  ensureDominators(f);
  rpo = Slice<Block*>{f->rpo.p, f->rpo.n};
  order = Slice<i32>{f->domOrder.p, f->domOrder.n};
  idom = Slice<i32>{f->domIdom.p, f->domIdom.n};
  domIn = Slice<u32>{f->domIn.p, f->domIn.n};
  domOut = Slice<u32>{f->domOut.p, f->domOut.n};
  if (f->blocks.n <= 1) {
    headerList.clear();
    loopHeadersEpoch = f->cfgEpoch;
  }
  domEpoch = domHolds = f->cfgEpoch;
}

RIVR_NOINLINE void Opt::verifyDom(Block* a, Block* b) {
  for (Block* x : {a, b})
    if (domHolds != f->cfgEpoch || x->id >= order.n || (order[x->id] >= 0 && rpo[(u32)order[x->id]] != x))
      fatal("verify-ir in '%s' B%u: dominators of an older flow graph", S(f->name), x->id);
}

RIVR_NOINLINE void Opt::ensureDomKids() {
  dominators();
  u32 nb = f->blocks.n;
  if (domKidsEpoch == f->cfgEpoch && firstKid.n == nb)
    return;
  firstKid.assign(nb, -1);
  nextSib.assign(nb, -1);
  for (u32 k = rpo.n; k-- > 0;) {
    Block* b = rpo[k];
    if (b->id && idom[b->id] >= 0) {
      i32 p = idom[b->id];
      nextSib[b->id] = firstKid[p];
      firstKid[p] = (i32)b->id;
    }
  }
  domKidsEpoch = f->cfgEpoch;
}

RIVR_NOINLINE const Vec<Block*>& Opt::loopHeaders() {
  dominators();
  if (loopHeadersEpoch == f->cfgEpoch)
    return headerList;
  headerList.clear();
  if (!f->domTree)
    for (Block* b : rpo)
      if (irLoopHeader(f, b))
        headerList.push(b);
  loopHeadersEpoch = f->cfgEpoch;
  return headerList;
}

RIVR_NOINLINE bool Opt::samePhi(Inst* x, Inst* y) {
  if (x->op != Op::Phi || x->bb != y->bb || x->ty != y->ty || x->args.n != y->args.n)
    return false;
  for (u32 k = 0; k < x->args.n; k++) {
    Inst *a = x->args[k], *c = y->args[k];
    if (a != c && !(isC(a) && isC(c) && a->ty == c->ty && a->imm == c->imm))
      return false;
  }
  return true;
}

// vector values stay in their block: they have no spill slots, and the
// vectorizer counts their registers per block
void Opt::cse() {
  bool keepW = wEpoch == irEpoch;
  if (f->blocks.n > 1)
    ensureDomKids();
  else {
    firstKid.resize(1);
    firstKid[0] = -1;
  }
  u32 n = 64;
  while (n < f->nextId)
    n *= 2;
  if (heads.n < n) {
    heads.resize(n);
    heads.fill(-1);
  }
  ents.clear();
  ents.reserve(f->nextId);
  u32 mask = n - 1;
  static thread_local Vec<u32> marks;
  marks.clear();
  auto visit = [&](Block* b) {
    marks.pushFast(ents.n);
    u32 callGen = 0;
    bool leaf = firstKid[b->id] < 0;
    Inst** ip = b->insts.p;
    u32 ni = b->insts.n;
    for (u32 idx = 0; idx < ni; idx++) {
      Inst* i = ip[idx];
      if (i->dead)
        continue;
      if (isCall(i->op) || i->op == Op::Syscall || i->op == Op::Asm || i->op == Op::VLen)
        callGen++;
      // phis of one block with equal operands are one value
      if (i->op == Op::Phi) {
        u64 h = ((u64)(uintptr_t)b >> 3) * 0x9E3779B97F4A7C15ull;
        for (Inst* a : i->args)
          h = h * 31 + (isC(a) ? (u64)a->imm ^ a->ty : ((u64)(uintptr_t)a >> 3));
        Inst* found = nullptr;
        for (i32 e = heads[h & mask]; e >= 0 && !found; e = ents[e].next)
          if (ents[e].h == h && samePhi(ents[e].i, i))
            found = ents[e].i;
        if (found) {
          replace(i, found);
          continue;
        }
        if (!leaf || idx + 2 < ni) {
          ents.p[ents.n++] = Entry{h, i, heads[h & mask], callGen};
          heads[h & mask] = (i32)ents.n - 1;
        }
        continue;
      }
      // (VMach only here: moved to another block it may precede the test for its unit)
      bool vecOp = M->vec.bytes && (i->op == Op::VSplat || i->op == Op::VPack || i->op == Op::VMach);
      // the bits of its operands count, not their lanes
      if (i->op == Op::VMach && i->imm)
        for (u32 k = 0; k < i->args.n; k++)
          for (Inst* c = i->args[k]; c->op == Op::VMach && !c->imm && isVecTy(c->args[0]->ty); c = i->args[k])
            setArg(i, k, c->args[0]);
      bool constCall = isConstCall(*M, i);
      if (!numberable(i) && !vecOp && !constCall)
        continue;
      u64 h = valueHash(i);
      Inst* found = nullptr;
      u32 foundCallGen = 0;
      for (i32 e = heads[h & mask]; e >= 0; e = ents[e].next)
        if (ents[e].h == h && valueEqual(ents[e].i, i)) {
          found = ents[e].i;
          foundCallGen = ents[e].callGen;
          break;
        }
      if (found && (!isVecTy(i->ty) || (found->bb == b && (M->vec.bytes || foundCallGen == callGen)))) {
        if (found->ptr)
          found->noOvf &= i->noOvf;
        replace(i, found);
        continue;
      }
      if (!leaf || idx + 2 < ni) {
        ents.p[ents.n++] = Entry{h, i, heads[h & mask], callGen};
        heads[h & mask] = (i32)ents.n - 1;
      }
    }
  };
  domWalk(visit, [&] {
    for (; ents.n > marks.back(); ents.pop())
      heads[ents.back().h & mask] = ents.back().next;
    marks.pop();
  });
  if (marks.cap > 4096)
    marks.reset();
  if (keepW)
    wEpoch = irEpoch;
}

bool Opt::ordered(Inst* i) {
  return i->op == Op::Load || i->op == Op::VLoad || i->op == Op::DivS || i->op == Op::DivU || i->op == Op::RemS ||
         i->op == Op::RemU || ((i->op == Op::Clz || i->op == Op::Ctz) && i->sign);
}

// x and y are one operation of operands equal by eq
template <class Eq>
static bool sameOpBy(Inst* x, Inst* y, Eq eq) {
  if (x->op != y->op || x->ty != y->ty || x->imm != y->imm || x->size != y->size || x->sign != y->sign ||
      x->aux != y->aux || x->args.n != y->args.n)
    return false;
  if (x->args.n == 2 && commutative(x->op) && eq(x->args[0], y->args[1]) && eq(x->args[1], y->args[0]))
    return true;
  for (u32 k = 0; k < x->args.n; k++)
    if (!eq(x->args[k], y->args[k]))
      return false;
  return true;
}

bool Opt::sameOp(Inst* x, Inst* y) {
  return sameOpBy(x, y, sameOperand);
}

void Opt::moveToEnd(Inst* i, Block* B) {
  if (isMemOrAddrOp(i->op))
    memEpoch++;
  i->bb = B;
  B->insts.insert(B->insts.n - 1, i);
}

void Opt::hoistCommon() {
  if (f->blocks.n <= 1)
    return;
  Vec<u8>& late = scrByte;
  Vec<HEnt>& ents = scrHEnts;
  Vec<i32>& heads = scrI32;
  bool haveDom = false;
  // twin: s0's operation for a matched one of either side; pairs: s0's and
  // s1's to move up, in s0's order; sunk: their stores for the join, last first
  Vec<Inst*>&twin = scrInsts, &pairs = scrInsts2, &sunk = scrInsts3;
  twin.assign(f->nextId, nullptr);
  auto rep = [&](Inst* a) { return twin[a->id] ? twin[a->id] : a; };
  auto eq = [&](Inst* a, Inst* b) { return sameOperand(rep(a), rep(b)); };
  for (Block* B : f->blocks) {
    Inst* t = B->term();
    if (!t || t->op != Op::CondBr)
      continue;
    Block *s0 = t->tgt[0], *s1 = t->tgt[1];
    if (s0 == s1 || s0 == B || s1 == B || s0->preds.n != 1 || s1->preds.n != 1)
      continue;
    // not from a loop's body and what follows it into its test: the next
    // step's value would live through the body
    if (!M->size && B->preds.n > 1) {
      if (!haveDom)
        dominators();
      haveDom = true;
      bool in0 = false, in1 = false;
      for (Block* p : B->preds) {
        in0 |= dominates(s0, p);
        in1 |= dominates(s1, p);
      }
      if (in0 != in1)
        continue;
    }
    late.resize(f->nextId);
    twin.resize(f->nextId);
    u32 n = 16;
    while (n < 2 * s1->insts.n)
      n *= 2;
    heads.assign(n, -1);
    ents.clear();
    pairs.clear();
    sunk.clear();
    // i's operands are available at the end of B
    auto avail = [&](Inst* i, Block* s) {
      for (Inst* a : i->args)
        if (a->bb == s && !leaf(a) && !twin[a->id])
          return false;
      return true;
    };
    auto can = [&](Inst* i, Block* s) {
      return !i->dead && i->op != Op::Phi && !leaf(i) && !isVecTy(i->ty) &&
             (numberable(i) || (i->op == Op::Load && !i->vol)) && avail(i, s);
    };
    auto key = [&](Inst* i) {
      u64 h = (u64)i->op * 1000003u ^ (u64)i->ty * 7919u ^ (u64)i->imm * 31u ^ (u64)i->size << 8 ^ (u64)i->sign;
      u64 sum = 0, seq = 0;
      for (Inst* a : i->args) {
        u64 k = leaf(a) ? valueHash(a) : ((u64)(uintptr_t)rep(a) >> 3) * 0xC2B2AE3D27D4EB4Full;
        sum += k;
        seq = seq * 31 ^ k;
      }
      return h ^ (commutative(i->op) ? sum : seq);
    };
    // s1's candidates, more as their operands and the stores before them are matched
    auto offer = [&](Inst* j) {
      if (j->bb != s1 || twin[j->id] || !can(j, s1) || (late[j->id] && ordered(j)))
        return;
      u64 h = key(j);
      ents.push(HEnt{h, j, heads[h & (n - 1)]});
      heads[h & (n - 1)] = (i32)ents.n - 1;
    };
    auto match = [&](Inst* i, Inst* j) {
      twin[i->id] = twin[j->id] = i;
      pairs.push(i);
      pairs.push(j);
    };
    // e1: s1's first effect not matched; o1: the loads and divisions before
    // it are matched up to here
    u32 e1 = s1->insts.n, o1 = 0;
    for (u32 k = s1->insts.n; k-- > 0;) {
      late[s1->insts[k]->id] = 0;
      if (effect(s1->insts[k])) {
        for (u32 l = k + 1; l < e1; l++)
          late[s1->insts[l]->id] = 1;
        e1 = k;
      }
    }
    for (Inst* j : s1->insts)
      offer(j);
    // side, ord: an effect, a load or division of s0 before i stays
    bool side = false, ord = false;
    for (Inst* i : s0->insts) {
      if (i->dead)
        continue;
      Inst* j = nullptr;
      // a store both sides begin with, after what moves up as well
      if (i->op == Op::Store && !i->vol && !side && !ord && avail(i, s0) && e1 < s1->insts.n &&
          sameOpBy(i, s1->insts[e1], eq) && !s1->insts[e1]->vol) {
        j = s1->insts[e1];
        for (; j && o1 < e1; o1++)
          if (!s1->insts[o1]->dead && ordered(s1->insts[o1]) && !twin[s1->insts[o1]->id])
            j = nullptr;
        if (j) {
          match(i, j);
          for (o1 = ++e1; e1 < s1->insts.n && !effect(s1->insts[e1]); e1++) {
            late[s1->insts[e1]->id] = 0;
            if (ordered(s1->insts[e1]))
              offer(s1->insts[e1]);
          }
          continue;
        }
      }
      bool now = side;
      side |= effect(i);
      if (can(i, s0) && !(now && ordered(i))) {
        u64 h = key(i);
        for (i32 e = heads[h & (n - 1)]; e >= 0 && !j; e = ents[e].next)
          if (ents[e].h == h && !twin[ents[e].i->id] && sameOpBy(i, ents[e].i, eq))
            j = ents[e].i;
      }
      if (!j) {
        ord |= ordered(i);
        continue;
      }
      match(i, j);
      for (u32 u = 0; u < j->users.n; u++)
        offer(j->users[u]);
    }
    // stores to one address both sides end with move into their join
    Inst *t0 = s0->term(), *t1 = s1->term();
    Block* J = t0->op == Op::Br && t1->op == Op::Br && t0->tgt[0] == t1->tgt[0] ? t0->tgt[0] : nullptr;
    if (J && J->preds.n == 2) {
      auto last = [&](Block* s, u32& k) -> Inst* {
        while (k-- > 0) {
          Inst* i = s->insts[k];
          if (i->dead || i->op == Op::DbgValue || twin[i->id] || (isPure(i) && !ordered(i)))
            continue;
          return i->op == Op::Store && !i->vol ? i : nullptr;
        }
        return nullptr;
      };
      u32 k0 = s0->insts.n - 1, k1 = s1->insts.n - 1;
      for (;;) {
        Inst *x = last(s0, k0), *y = last(s1, k1);
        if (!x || !y || x->size != y->size || x->imm != y->imm || x->aux != y->aux || x->sign != y->sign ||
            x->args[1]->ty != y->args[1]->ty || !eq(x->args[0], y->args[0]))
          break;
        Inst* a = x->args[0];
        if (a->bb == s0 && !leaf(a) && !twin[a->id])
          break;
        twin[x->id] = twin[y->id] = x;
        sunk.push(x);
        sunk.push(y);
      }
    }
    // r: what stays on a side; spec: if-conversion can handle the remaining operations
    u32 r[2] = {};
    Inst* stores[countof(r)] = {};
    bool spec = (J || (t0->op == Op::Ret && t1->op == Op::Ret));
    for (u32 k = 0; k < countof(r); k++)
      for (Inst* i : (k ? s1 : s0)->insts)
        if (!i->dead && !twin[i->id] && !leaf(i) && i->op != Op::DbgValue) {
          r[k]++;
          spec &= i == t0 || i == t1 || ifcSafe(i, J ? &stores[k] : nullptr);
        }
    // Even with other predecessors at the join, if-conversion can combine one store per side.
    Inst *st0 = stores[0], *st1 = stores[1];
    if (st0 || st1)
      spec &= st0 && st1 && rep(st0->args[0]) == rep(st1->args[0]) && st0->size == st1->size && st0->imm == st1->imm;
    for (Inst* i : pairs)
      twin[i->id] = nullptr;
    for (Inst* i : sunk)
      twin[i->id] = nullptr;
    // only where a side is left with its jump or both with what if-conversion takes (or for size)
    if (!(pairs.n || sunk.n) || !(M->size || r[0] == 1 || r[1] == 1 || (spec && std::max(r[0], r[1]) <= IFC_MAX + 1)))
      continue;
    for (u32 k = 0; k < pairs.n; k += 2) {
      Inst *i = pairs[k], *j = pairs[k + 1];
      for (Inst* a : i->args)
        if (a->bb == s0)
          moveToEnd(a, B);
      moveToEnd(i, B);
      if (i->lowBits != j->lowBits)
        i->lowBits = 0;
      if (i->tc != j->tc)
        i->tc = TC_ANY;
      i->ptr &= j->ptr;
      i->noOvf &= j->noOvf;
      replace(j, i);
    }
    for (u32 k = 0; k < sunk.n; k += 2) {
      Inst *x = sunk[k], *y = sunk[k + 1], *v = x->args[1], *w = y->args[1];
      bool one = sameOperand(v, w);
      for (u32 a = 0; a < 2; a++)
        if (x->args[a]->bb == s0 && (!a || one))
          moveToEnd(x->args[a], B);
      if (!one) {
        Inst* p = insertAt(J, 0, Op::Phi, v->ty, x->loc);
        addArg(p, J->preds[0] == s0 ? v : w);
        addArg(p, J->preds[0] == s0 ? w : v);
        setArg(x, 1, p);
      }
      u32 at = 0;
      while (J->insts[at]->op == Op::Phi)
        at++;
      x->bb = J;
      J->insts.insert(at, x);
      if (x->tc != y->tc)
        x->tc = TC_ANY;
      memEpoch++;
      kill(y);
    }
    u32 w = 0;
    for (Inst* i : s0->insts)
      if (i->bb == s0)
        s0->insts[w++] = i;
    s0->insts.resize(w);
  }
}

void Opt::Repair::reset(u8 t) {
  ty = t;
  none = nullptr;
  dead = nullptr;
  u32 n = o.f->blocks.n;
  if (!numbered) {
    for (u32 k = 0; k < n; k++)
      o.f->blocks[k]->id = k;
    numbered = true;
  }
  if (end.n < n) {
    end.resize(n);
    phi.resize(n);
    endGen.resize(n);
    phiGen.resize(n);
    defGen.resize(n);
  }
  ends.clear();
  phis.clear();
  if (!++gen) {
    endGen.fill(0);
    phiGen.fill(0);
    defGen.fill(0);
    gen = 1;
  }
}

Inst* Opt::Repair::atEntry(Block* b, bool make) {
  u32 base = chain.n;
  Inst* v = nullptr;
  Block* at = b;
  while (at->preds.n == 1) {
    Block* p = at->preds[0];
    if (Inst* e = getEnd(p->id)) {
      v = e;
      break;
    }
    if (p == b || chain.n - base >= o.f->blocks.n) {
      if (!make)
        break;
      if (dead)
        v = dead;
      else if (!none)
        fatal("internal: SSA repair without a reaching definition");
      else
        v = none;
      break;
    }
    chain.push(p);
    at = p;
  }
  if (!v && !make && (at->preds.n < 2 || !getPhi(at->id))) {
    chain.n = base;
    return nullptr;
  }
  if (!v && !at->preds.n) {
    if (dead && at != o.f->blocks[0])
      v = dead;
    else if (!none)
      fatal("internal: SSA repair without a reaching definition");
    else
      v = none;
  }
  if (!v) {
    Inst* ph = getPhi(at->id);
    if (!ph) {
      Inst* x = o.f->newInst(Op::Phi, ty, at, at->insts.n ? at->insts[0]->loc : Loc());
      setPhi(at->id, x);
      if (!isDef(at->id))
        setEnd(at->id, x);
      for (Block* p : at->preds)
        o.addArg(x, atEnd(p));
      // Braun et al. (CC 2013), Algorithm 2: collapse trivial phi before inserting into at->insts.
      Inst* same = nullptr;
      bool trivial = true;
      for (Inst* a : x->args) {
        if (a == x || a == same)
          continue;
        if (same) {
          trivial = false;
          break;
        }
        same = a;
      }
      if (trivial) {
        if (!same)
          same = dead ? dead : none;
        if (same) {
          setPhi(at->id, same);
          if (!isDef(at->id) && getEnd(at->id) == x)
            setEnd(at->id, same);
          if (x->users.n) {
            subst(x, same);
            o.replace(x, same);
          } else {
            o.kill(x);
          }
          ph = same;
        } else {
          at->insts.insert(0, x);
          ph = x;
        }
      } else {
        at->insts.insert(0, x);
        ph = x;
      }
    }
    v = ph;
  }
  for (u32 k = base; make && k < chain.n; k++)
    setEnd(chain[k]->id, v);
  chain.n = base;
  if (make && at != b && !isDef(b->id) && b->preds.n == 1)
    setEnd(b->id, v);
  return v;
}

// after the arguments, slots and their debug markers (-g must not move it)
Inst* Opt::Repair::entryConst(Inst* x) {
  Block* e = o.f->blocks[0];
  u32 at = 0;
  while (at < e->insts.n &&
         (e->insts[at]->op == Op::Arg || e->insts[at]->op == Op::Slot || e->insts[at]->op == Op::DbgValue))
    at++;
  Inst* c = o.insertAt(e, at, Op::Const, x->ty, x->loc);
  c->imm = x->imm;
  return c;
}

RIVR_NOINLINE void Opt::Repair::rewrite(Inst* v, const Vec<u8>* skip) {
  us.clear();
  if (seen.n < o.f->nextId)
    seen.resize(o.f->nextId);
  if (!++seenGen) {
    seen.fill(0);
    seenGen = 1;
  }
  for (Inst* u : v->users)
    if ((!skip || u->bb->id >= skip->n || !(*skip)[u->bb->id]) && seen[u->id] != seenGen) {
      seen[u->id] = seenGen;
      us.push(u);
    }
  if (v->op == Op::Const) {
    if (v->bb == o.f->blocks[0])
      return;
    Inst* c = nullptr;
    for (Inst* u : us) {
      if (u->dead || u->op == Op::DbgValue)
        continue;
      if (u->op == Op::Phi) {
        for (u32 k = 0; k < u->args.n; k++)
          if (u->args[k] == v)
            o.setArg(u, k, c ? c : c = entryConst(v));
      } else if (!isDef(u->bb->id)) {
        o.swapArg(u, v, c ? c : c = entryConst(v));
      }
    }
    for (Inst* u : us) {
      if (u->dead || u->op != Op::DbgValue || isDef(u->bb->id))
        continue;
      if (c)
        o.swapArg(u, v, c);
      else
        dropArgs(u);
    }
    return;
  }
  for (Inst* u : us) {
    if (u->dead || u->op == Op::Phi || u->op == Op::DbgValue)
      continue;
    if (isDef(u->bb->id))
      continue;
    Inst* r = atEntry(u->bb);
    if (r != v)
      o.swapArg(u, v, r);
  }
  for (Inst* u : us) {
    if (u->dead || u->op != Op::Phi || getPhi(u->bb->id) == u)
      continue;
    for (u32 k = 0; k < u->args.n; k++) {
      if (u->args[k] != v)
        continue;
      Inst* r = atEnd(u->bb->preds[k]);
      if (r != v)
        o.setArg(u, k, r);
    }
  }
  // a debug marker takes the value where one reaches it; it asks for no phi
  // (-g must not change the code)
  for (Inst* u : us) {
    if (u->dead || u->op != Op::DbgValue || isDef(u->bb->id))
      continue;
    Inst* r = atEntry(u->bb, false);
    if (!r)
      dropArgs(u);
    else if (r != v)
      o.swapArg(u, v, r);
  }
}

void Opt::Repair::copied(Block* b, Inst* x, Block* c, Inst* nx) {
  // a phi reads its operand at the end of a predecessor, not in its block
  bool outside = false;
  for (Inst* u : x->users)
    outside |= u->op == Op::Phi || (u->op != Op::DbgValue && u->bb != b);
  if (!outside) {
    for (u32 q = x->users.n; q-- > 0;)
      if (x->users[q]->op == Op::DbgValue && x->users[q]->bb != b)
        dropArgs(x->users[q]);
    return;
  }
  if (x->op == Op::Const) {
    if (x->bb == o.f->blocks[0])
      return;
    Inst* ec = entryConst(x);
    own.clear();
    for (Inst* u : x->users)
      if (u->op == Op::Phi || u->bb != b)
        own.push(u);
    for (Inst* u : own)
      o.swapArg(u, x, ec);
    return;
  }
  reset(x->ty);
  dead = x;  // uses in blocks left unreachable
  define(b, x);
  define(c, nx);
  own.clear();
  for (Inst* u : x->users)
    if (u->bb == c && u->op != Op::DbgValue)
      own.push(u);
  for (Inst* u : own)
    o.swapArg(u, x, atEntry(c));
  rewrite(x);
  for (u32 q = x->users.n; q-- > 0;) {
    Inst* u = x->users[q];
    if (u->bb != c || u->op != Op::DbgValue)
      continue;
    Inst* r = atEntry(c, false);
    if (!r)
      dropArgs(u);
    else if (r != x)
      o.swapArg(u, x, r);
  }
}

// every operand v of u becomes r
void Opt::swapArg(Inst* u, Inst* v, Inst* r) {
  for (u32 k = 0; k < u->args.n; k++)
    if (u->args[k] == v)
      setArg(u, k, r);
}

// --- jump threading ---

// The value x of block T on the edge from its k-th predecessor p, when
// known: a constant, or p's own branch condition, which the edge decides
// (exact for compares, else only nonzero).
bool Opt::edgeValue(Block* T, u32 k, Inst* x, i64& v, bool& exact, u32 depth) {
  Block* p = T->preds[k];
  exact = true;
  if (isC(x) && !isFloatTy(x->ty)) {
    v = x->imm;
    return true;
  }
  if (x->bb != T || depth > 4)
    return false;
  if (x->op == Op::Phi) {
    Inst* a = x->args[k];
    if (isC(a) && !isFloatTy(a->ty)) {
      v = a->imm;
      return true;
    }
    Inst* t = p->term();
    if (t && t->op == Op::CondBr && t->args[0] == a && t->tgt[0] != t->tgt[1]) {
      v = t->tgt[0] == T ? 1 : 0;
      exact = !v || isCmp(a->op) || isFCmp(a->op);
      return true;
    }
    return false;
  }
  i64 a, b;
  bool ea, eb;
  if ((x->op == Op::SExt || x->op == Op::ZExt) && x->ty == IT_W)
    return edgeValue(T, k, x->args[0], a, ea, depth + 1) && ea && foldUnary(x->op, IT_W, IT_W, a, x->imm, false, M->wordBits, v);
  if (!binary(x->op) || x->op == Op::RotL || x->op == Op::RotR || isFloatTy(x->args[0]->ty))
    return false;
  if (!edgeValue(T, k, x->args[0], a, ea, depth + 1) || !edgeValue(T, k, x->args[1], b, eb, depth + 1) || !ea || !eb)
    return false;
  return foldBinary(x->op, x->args[0]->ty, a, b, M->wordBits, v, (u32)x->imm);
}

// facts on the edge from T's k-th predecessor: its branch, then those at
// the entry of each dominator reached through a single conditional edge
void Opt::edgeFacts(Block* T, u32 k, Vec<Fact>& fs) {
  Block* p = T->preds[k];
  Inst* t = p->term();
  if (t && t->op == Op::CondBr && t->tgt[0] != t->tgt[1])
    fs.push(Fact{t->args[0], t->tgt[0] == T});
  factsAt(p, fs);
}

// facts at b's entry: the branches into each dominator entered over a
// single conditional edge (current dominators)
void Opt::factsAt(Block* b, Vec<Fact>& fs) {
  for (u32 d = 0; d < 16 && b != f->blocks[0] && b->id < idom.n && f->blocks[b->id] == b; d++) {
    if (b->preds.n == 1) {
      Inst* q = b->preds[0]->term();
      if (q && q->op == Op::CondBr && q->tgt[0] != q->tgt[1])
        fs.push(Fact{q->args[0], q->tgt[0] == b});
    }
    i32 id = idom[b->id];
    if (id < 0 || id == (i32)b->id)
      break;
    b = f->blocks[(u32)id];
  }
}

// x op c with x not constant: x, c and whether the operands were swapped
bool Opt::cmpConst(Op op, Inst* a0, Inst* a1, Inst*& x, i64& c, bool& swapped) {
  if (!isCmp(op))
    return false;
  swapped = isC(a0);
  x = swapped ? a1 : a0;
  Inst* k = swapped ? a0 : a1;
  if (!isC(k) || isC(x) || isFloatTy(k->ty))
    return false;
  c = k->imm;
  return true;
}

// whether x (op) c holds for x = v, all values in the compare's width
bool Opt::holds(Op op, bool swapped, i64 v, i64 c) {
  i64 a = swapped ? c : v, b = swapped ? v : c;
  switch (op) {
  case Op::Eq: return a == b;
  case Op::Ne: return a != b;
  case Op::LtS: return a < b;
  case Op::LeS: return a <= b;
  case Op::LtU: return (u64)a < (u64)b;
  default: return (u64)a <= (u64)b;
  }
}

// the outcome of compare q on the edge into T from its k-th predecessor
bool Opt::edgeDecides(Block* T, u32 k, Inst* q, i64& out) {
  // Equal phi operands in different blocks can come from different edges.
  if ((!isCmp(q->op) && !isFCmp(q->op)) || q->args.n != 2)
    return false;
  scrFacts.clear();
  edgeFacts(T, k, scrFacts);
  Inst *a0 = q->args[0], *a1 = q->args[1];
  if (a0->op == Op::Phi && a0->bb == T)
    a0 = a0->args[k];
  if (a1->op == Op::Phi && a1->bb == T)
    a1 = a1->args[k];
  return decides(scrFacts, q->op, a0, a1, (u32)q->imm, out);
}

static bool matchMin(Inst* m, bool sgn, Inst*& a, Inst*& b) {
  if (m->op == (sgn ? Op::SMin : Op::UMin) && m->args.n == 2) {
    a = m->args[0];
    b = m->args[1];
    return true;
  }
  if (m->op == Op::Select && m->args.n == 3) {
    Inst *c = m->args[0], *t = m->args[1], *e = m->args[2];
    if (!c->imm && c->args.n == 2 && (c->op == (sgn ? Op::LtS : Op::LtU) || c->op == (sgn ? Op::LeS : Op::LeU)) &&
        c->args[0] == t && c->args[1] == e) {
      a = t;
      b = e;
      return true;
    }
  }
  return false;
}

static Inst* splitAddConst(Inst* x, i64& off) {
  off = 0;
  if (x->op == Op::Add && !x->imm && x->args.n == 2) {
    if (Opt::isC(x->args[1])) {
      off = x->args[1]->imm;
      return x->args[0];
    }
    if (Opt::isC(x->args[0])) {
      off = x->args[0]->imm;
      return x->args[1];
    }
  } else if (x->op == Op::Sub && !x->imm && x->args.n == 2 && Opt::isC(x->args[1]) && x->args[1]->imm != INT64_MIN) {
    off = -x->args[1]->imm;
    return x->args[0];
  }
  return x;
}

static RIVR_NOINLINE u32 provesMinRel(Opt& o, const Opt::Fact* fp, u32 nf, Inst* lhs, Inst* rhs, bool s, i64 smax) {
  i64 lOff = 0;
  Inst* lBase = splitAddConst(lhs, lOff);
  Op ltOp = s ? Op::LtS : Op::LtU, leOp = s ? Op::LeS : Op::LeU;
  for (u32 fi = 0; fi < nf; fi++) {
    const Opt::Fact& F = fp[fi];
    if (F.c->imm || F.c->args.n != 2)
      continue;
    Inst *fl, *fr;
    bool fStrict;
    if (F.c->op == ltOp && F.v)
      fl = F.c->args[0], fr = F.c->args[1], fStrict = true;
    else if (F.c->op == leOp && F.v)
      fl = F.c->args[0], fr = F.c->args[1], fStrict = false;
    else if (F.c->op == leOp && !F.v)
      fl = F.c->args[1], fr = F.c->args[0], fStrict = true;
    else if (F.c->op == ltOp && !F.v)
      fl = F.c->args[1], fr = F.c->args[0], fStrict = false;
    else
      continue;
    i64 rOff = 0;
    Inst* rBase = splitAddConst(fr, rOff);
    Inst *ma, *mb;
    bool rMatch = rBase == rhs || (matchMin(rBase, s, ma, mb) && (ma == rhs || mb == rhs));
    if (!rMatch)
      continue;
    if (fl == lhs && rOff == 0)
      return fStrict ? 2u : 1u;
    if (s && fl == lBase && lOff >= 0 && rOff < 0 && rOff > INT64_MIN && -rOff <= smax && lOff <= -rOff) {
      Inst zero{};
      zero.op = Op::Const;
      zero.ty = IT_W;
      i64 zv = 0;
      if (o.decides(fp, nf, Op::LtS, rBase, &zero, 0, zv, true) && !zv)
        return (fStrict || lOff < -rOff) ? 2u : 1u;
    }
  }
  return 0u;
}

static RIVR_NOINLINE void bumpFactCnt(u32* factCntP, u32 maxId, Inst* c, i32 d) {
  auto bump = [&](Inst* x) {
    if (!Opt::isC(x) && x->id < maxId)
      factCntP[x->id] += (u32)d;
  };
  if (c->id < maxId)
    factCntP[c->id] += (u32)d;
  if (c->args.n == 2) {
    for (u32 k = 0; k < 2; k++) {
      Inst* a = c->args[k];
      if (Opt::isC(a))
        continue;
      bump(a);
      i64 off;
      Inst* base = splitAddConst(a, off);
      if (base != a)
        bump(base);
      Inst *ma, *mb;
      if (matchMin(base, true, ma, mb) || matchMin(base, false, ma, mb)) {
        bump(ma);
        bump(mb);
      }
      if ((a->op == Op::And || a->op == Op::ShrL) && a->args.n == 2) {
        if (Opt::isC(a->args[1]) && !Opt::isC(a->args[0]))
          bump(a->args[0]);
        else if (a->op == Op::And && Opt::isC(a->args[0]) && !Opt::isC(a->args[1]))
          bump(a->args[1]);
      }
    }
  }
}

// the outcome of compare op a0, a1 (imm 32: of the low 32 bits) under fs
RIVR_NOINLINE bool Opt::decides(const Fact* fp, u32 nf, Op op, Inst* a0, Inst* a1, u32 imm, i64& out, bool rev) {
  if (!nf)
    return false;
  if (rev) {
    for (u32 fi = nf; fi-- > 0;) {
      const Fact& F = fp[fi];
      if (F.c->op == op && F.c->imm == imm && F.c->args.n == 2 && F.c->args[0] == a0 && F.c->args[1] == a1) {
        out = F.v;
        return true;
      }
    }
  } else {
    for (u32 fi = 0; fi < nf; fi++) {
      const Fact& F = fp[fi];
      if (F.c->op == op && F.c->imm == imm && F.c->args.n == 2 && F.c->args[0] == a0 && F.c->args[1] == a1) {
        out = F.v;
        return true;
      }
    }
  }
  if (isCmp(op)) {
    u32 w = imm == 32 ? 32 : M->wordBits;
    auto relMask = [](Op o, bool sw, bool v) -> u8 {
      u8 m = o == Op::Eq ? 2 : o == Op::Ne                  ? 5
                           : (o == Op::LtS || o == Op::LtU) ? 1
                                                            : 3;
      if (sw)
        m = (u8)((m & 2) | ((m & 1) << 2) | ((m & 4) >> 2));
      return v ? m : (u8)(m ^ 7);
    };
    u8 sm = 7, um = 7;
    for (u32 fi = 0; fi < nf; fi++) {
      const Fact& F = fp[fi];
      if (!isCmp(F.c->op) || F.c->args.n != 2 || (F.c->imm == 32 ? 32u : M->wordBits) != w)
        continue;
      bool sw;
      if (F.c->args[0] == a0 && F.c->args[1] == a1)
        sw = false;
      else if (F.c->args[0] == a1 && F.c->args[1] == a0)
        sw = true;
      else
        continue;
      u8 m = relMask(F.c->op, sw, F.v);
      if (F.c->op == Op::Eq || F.c->op == Op::Ne) {
        sm &= m;
        um &= m;
      } else if (F.c->op == Op::LtS || F.c->op == Op::LeS) {
        sm &= m;
      } else {
        um &= m;
      }
      if (!(sm & 2))
        um &= 5;
      else if (sm == 2)
        um &= 2;
      if (!(um & 2))
        sm &= 5;
      else if (um == 2)
        sm &= 2;
    }
    if (!sm || !um)
      return false;
    u8 qm = relMask(op, false, true);
    u8 dom = (op == Op::LtU || op == Op::LeU) ? um : sm;
    if ((dom & qm) == dom) {
      out = 1;
      return true;
    }
    if (!(dom & qm)) {
      out = 0;
      return true;
    }
    // propagate min(a, b) upper bounds (including x < min(a, b) - c => x + d < a, b when min >= 0)
    if (!imm && !isC(a0) && !isC(a1)) {
      bool sgn = op != Op::LtU && op != Op::LeU;
      i64 smax = w >= 64 ? INT64_MAX : (1ll << (w - 1)) - 1;
      u32 r01 = provesMinRel(*this, fp, nf, a0, a1, sgn, smax);
      u32 r10 = r01 == 2 ? 0 : provesMinRel(*this, fp, nf, a1, a0, sgn, smax);
      if (op == Op::LtS || op == Op::LtU) {
        if (r01 == 2) {
          out = 1;
          return true;
        }
        if (r10 >= 1) {
          out = 0;
          return true;
        }
      } else if (op == Op::LeS || op == Op::LeU) {
        if (r01 >= 1) {
          out = 1;
          return true;
        }
        if (r10 == 2) {
          out = 0;
          return true;
        }
      } else if (r01 == 2 || r10 == 2) {
        out = op == Op::Ne;
        return true;
      }
    }
    // Bitwise-subset unsigned bound: (x & y) <=u x, so x <u B => (x & y) <u B (and <=u).
    if ((op == Op::LtU || op == Op::LeU) && !isC(a0) && a0->op == Op::And && a0->args.n == 2) {
      for (u32 j = 0; j < 2; j++) {
        Inst* bx = a0->args[j];
        if (isC(bx))
          continue;
        for (u32 fi = 0; fi < nf; fi++) {
          const Fact& F = fp[fi];
          if (!isCmp(F.c->op) || F.c->args.n != 2 || (F.c->imm == 32 ? 32u : M->wordBits) != w)
            continue;
          bool sw;
          if (F.c->args[0] == bx && F.c->args[1] == a1)
            sw = false;
          else if (F.c->args[0] == a1 && F.c->args[1] == bx)
            sw = true;
          else
            continue;
          u8 m = relMask(F.c->op, sw, F.v);
          if (F.c->op == Op::LtU || F.c->op == Op::LeU || (F.c->op == Op::Eq && F.v)) {
            if ((op == Op::LtU && m == 1) || (op == Op::LeU && (m & 4) == 0 && m)) {
              out = 1;
              return true;
            }
          }
        }
      }
    }
  }
  Inst* x;
  i64 c;
  bool sw;
  if (!cmpConst(op, a0, a1, x, c, sw))
    return false;
  u32 w = imm == 32 ? 32 : M->wordBits;
  u64 mask = lowMask(w);
  auto sx = [&](i64 v) { return w >= 64 ? v : (i64)((u64)v << (64 - w)) >> (64 - w); };
  // Known-bits (tristate) propagation from dominating masked/shifted/range facts:
  // only runs when the query or a dominating fact involves a bitmask/shift op.
  {
    Inst* base = x;
    u64 qMask = mask;
    u32 qShift = 0;
    if (x->op == Op::And && x->args.n == 2) {
      if (isC(x->args[1]) && !isC(x->args[0])) {
        base = x->args[0];
        qMask = (u64)x->args[1]->imm & mask;
      } else if (isC(x->args[0]) && !isC(x->args[1])) {
        base = x->args[1];
        qMask = (u64)x->args[0]->imm & mask;
      }
    } else if (!imm && x->op == Op::ShrL && x->args.n == 2 && !isC(x->args[0]) && isC(x->args[1]) && (u64)x->args[1]->imm < w) {
      base = x->args[0];
      qShift = (u32)x->args[1]->imm;
    }
    bool needBit = base != x;
    for (u32 fi = 0; !needBit && fi < nf; fi++) {
      const Inst* fc = fp[fi].c;
      if (fc->args.n == 2) {
        Op o0 = fc->args[0]->op, o1 = fc->args[1]->op;
        needBit = o0 == Op::And || o0 == Op::ShrL || o1 == Op::And || o1 == Op::ShrL;
      }
    }
    u64 kOne = 0, kZero = 0;
    bool gotBitFact = false;
    if (needBit) {
      if (base->zeroAbove && base->zeroAbove < w)
        kZero |= mask & ~lowMask(base->zeroAbove);
      for (u32 fi = 0; fi < nf; fi++) {
        const Fact& F = fp[fi];
        Inst* fy;
        i64 fd;
        bool fsw;
        if (F.c->args.n != 2 || (F.c->imm == 32 ? 32u : M->wordBits) != w ||
            !cmpConst(F.c->op, F.c->args[0], F.c->args[1], fy, fd, fsw))
          continue;
        Op fo = F.c->op;
        bool fv = F.v;
        if (fsw && fo != Op::Eq && fo != Op::Ne) {
          fo = fo == Op::LtS ? Op::LeS : fo == Op::LeS ? Op::LtS
                                     : fo == Op::LtU   ? Op::LeU
                                                       : Op::LtU;
          fv = !fv;
        }
        if (fo == Op::Ne) {
          fo = Op::Eq;
          fv = !fv;
        }
        if (fo == Op::Eq && fv) {
          u64 tv = (u64)fd & mask;
          if (fy == base) {
            kOne |= tv;
            kZero |= (~tv) & mask;
            gotBitFact = true;
          } else if (fy->op == Op::And && fy->args.n == 2) {
            Inst *ax = isC(fy->args[0]) ? fy->args[1] : fy->args[0],
                 *am = isC(fy->args[0]) ? fy->args[0] : fy->args[1];
            if (ax == base && isC(am)) {
              u64 m = (u64)am->imm & mask;
              if ((tv & ~m) == 0) {
                kOne |= tv & m;
                kZero |= (~tv) & m;
                gotBitFact = true;
              }
            }
          } else if (!imm && fy->op == Op::ShrL && fy->args.n == 2 && fy->args[0] == base && isC(fy->args[1]) && (u64)fy->args[1]->imm < w) {
            u32 s = (u32)fy->args[1]->imm;
            u64 m = lowMask(w - s);
            if ((tv & ~m) == 0) {
              kOne |= (tv << s) & mask;
              kZero |= (((~tv) & m) << s) & mask;
              gotBitFact = true;
            }
          }
        } else if ((fo == Op::LtU || fo == Op::LeU) && fv && fy == base) {
          u64 u = (u64)fd & mask;
          if (!(fo == Op::LtU && !u)) {
            u64 hi = fo == Op::LtU ? u - 1 : u;
            u32 bits = hi ? 64u - (u32)__builtin_clzll(hi) : 0u;
            if (bits < w) {
              kZero |= mask & ~lowMask(bits);
              gotBitFact = true;
            }
          }
        }
      }
    }
    if (gotBitFact && !(kOne & kZero)) {
      u64 qOne = qShift ? ((kOne >> qShift) & mask) : (kOne & qMask);
      u64 qZero = qShift ? (((kZero >> qShift) | (mask & ~lowMask(w - qShift))) & mask)
                         : ((kZero | (mask & ~qMask)) & mask);
      u64 known = (qOne | qZero) & mask;
      u64 cu = (u64)c & mask;
      if (op == Op::Eq || op == Op::Ne) {
        if ((cu & known) != qOne) {
          out = op == Op::Ne;
          return true;
        }
        if (known == mask) {
          out = (op == Op::Eq) == (qOne == cu);
          return true;
        }
      } else if (op == Op::LtU || op == Op::LeU) {
        u64 umin = qOne, umax = mask & ~qZero;
        bool lo = holds(op, sw, (i64)umin, (i64)cu);
        bool hi = holds(op, sw, (i64)umax, (i64)cu);
        if (lo == hi) {
          out = lo;
          return true;
        }
      } else if (op == Op::LtS || op == Op::LeS) {
        u64 sbit = 1ull << (w - 1);
        if (known & sbit) {
          i64 smin = sx((i64)qOne), smax = sx((i64)(mask & ~qZero)), cs = sx(c);
          bool lo = holds(op, sw, smin, cs);
          bool hi = holds(op, sw, smax, cs);
          if (lo == hi) {
            out = lo;
            return true;
          }
        }
      }
    }
  }
  Known K{w >= 64 ? INT64_MIN : -(1ll << (w - 1)), w >= 64 ? INT64_MAX : (1ll << (w - 1)) - 1, 0, mask, {}};
  for (u32 fi = 0; fi < nf; fi++) {
    const Fact& F = fp[fi];
    Inst* y;
    i64 d;
    bool fsw;
    if (F.c->args.n != 2 || !cmpConst(F.c->op, F.c->args[0], F.c->args[1], y, d, fsw) || y != x ||
        (F.c->imm == 32 ? 32u : M->wordBits) != w)
      continue;
    Op o = F.c->op;
    bool v = F.v;
    // normalized to x o d, true when v
    if (fsw && o != Op::Eq && o != Op::Ne) {
      // d < x is !(x <= d), d <= x is !(x < d)
      o = o == Op::LtS ? Op::LeS : o == Op::LeS ? Op::LtS
                               : o == Op::LtU   ? Op::LeU
                                                : Op::LtU;
      v = !v;
    }
    if (o == Op::Ne) {
      o = Op::Eq;
      v = !v;
    }
    i64 s = sx(d);
    u64 u = (u64)d & mask;
    // an edge no execution takes: nothing to decide
    if ((o == Op::LtS && v && s == sx((i64)(mask ^ (mask >> 1)))) || (o == Op::LeS && !v && s == (i64)(mask >> 1)) ||
        (o == Op::LtU && v && !u) || (o == Op::LeU && !v && u == mask))
      return false;
    switch (o) {
    case Op::Eq:
      if (v) {
        K.slo = std::max(K.slo, s);
        K.shi = std::min(K.shi, s);
        K.ulo = std::max(K.ulo, u);
        K.uhi = std::min(K.uhi, u);
      } else
        K.ne.push(s);
      break;
    case Op::LtS:  // x < s, or x >= s
      if (v)
        K.shi = std::min(K.shi, s - 1);
      else
        K.slo = std::max(K.slo, s);
      break;
    case Op::LeS:
      if (v)
        K.shi = std::min(K.shi, s);
      else
        K.slo = std::max(K.slo, s + 1);
      break;
    case Op::LtU:
      if (v)
        K.uhi = std::min(K.uhi, u - 1);
      else
        K.ulo = std::max(K.ulo, u);
      break;
    default:
      if (v)
        K.uhi = std::min(K.uhi, u);
      else
        K.ulo = std::max(K.ulo, u + 1);
      break;
    }
  }
  if (K.slo > K.shi || K.ulo > K.uhi)
    return false;
  auto trim = [&](auto& lo, auto& hi, auto v) {
    if (v == lo)
      return lo == hi ? -1 : (++lo, 1);
    if (v == hi)
      return (--hi, 1);
    return 0;
  };
  for (bool prog = K.ne.n != 0; prog;) {
    prog = false;
    for (i64 e : K.ne) {
      int a = trim(K.ulo, K.uhi, (u64)e & mask), b = trim(K.slo, K.shi, e);
      if (a < 0 || b < 0)
        return false;
      prog |= a > 0 || b > 0;
    }
  }
  // the non-negative parts of both views agree
  if (K.slo >= 0) {
    K.ulo = std::max(K.ulo, (u64)K.slo);
    K.uhi = std::min(K.uhi, (u64)K.shi);
  }
  if (K.uhi <= (mask >> 1)) {
    K.slo = std::max(K.slo, (i64)K.ulo);
    K.shi = std::min(K.shi, (i64)K.uhi);
  }
  if (K.slo > K.shi || K.ulo > K.uhi)
    return false;
  Op o = op;
  bool sgn = o == Op::LtS || o == Op::LeS;
  i64 cs = sgn ? sx(c) : (i64)((u64)c & mask);
  if (o == Op::Eq || o == Op::Ne) {
    i64 s = sx(c);
    u64 u = (u64)c & mask;
    bool never = s < K.slo || s > K.shi || u < K.ulo || u > K.uhi;
    for (i64 e : K.ne)
      never |= e == s;
    if (never) {
      out = o == Op::Ne;
      return true;
    }
    if (K.slo == K.shi) {
      out = (o == Op::Eq) == (K.slo == s);
      return true;
    }
    if (K.ulo == K.uhi) {
      out = (o == Op::Eq) == (K.ulo == u);
      return true;
    }
    return false;
  }
  // monotone in x: decided where both ends of the range agree
  bool lo = sgn ? holds(o, sw, K.slo, cs) : holds(o, sw, (i64)K.ulo, cs);
  bool hi = sgn ? holds(o, sw, K.shi, cs) : holds(o, sw, (i64)K.uhi, cs);
  if (lo != hi)
    return false;
  out = lo;
  return true;
}

// A branch or select whose condition the branches into its block's
// dominators decide (factsAt: the edge dominates it) takes the known
// value, so a loop's test of an invariant its guard tested folds.
void Opt::dominatingConditions() {
  if (f->blocks.n <= 1)
    return;
  ensureDomKids();
  if (!rpo.n)
    return;
  // (the rewrites keep every value: bounds found on the way stay)
  if (wEpoch != irEpoch)
    wEpoch = 0;
  wKeep = true;
  struct Mark {
    u32 facts, eqs;
  };
  struct EqFact {
    u32 id;
    i32 prev;
    i64 v;
  };
  static thread_local Vec<Mark> marks;  // by depth
  static thread_local Vec<EqFact> eqs;
  static thread_local Vec<i32> eqSlot;
  static thread_local Vec<u32> factCnt;
  marks.clear();
  eqs.clear();
  Vec<Fact>& fs = scrFacts;
  fs.clear();
  u32 maxId = f->nextId;
  if (eqSlot.n < maxId) {
    u32 old = eqSlot.n;
    eqSlot.resize(maxId);
    for (u32 k = old; k < maxId; k++)
      eqSlot.p[k] = -1;
  }
  if (factCnt.n < maxId) {
    u32 old = factCnt.n;
    factCnt.resize(maxId);
    memset(factCnt.p + old, 0, (size_t)(maxId - old) * sizeof(u32));
  }
  i32* eqSlotP = eqSlot.p;
  u32* factCntP = factCnt.p;
  // by block: the switch it is a case of (SW_SHARED: of several), how many
  // of its cases and the last (searching each switch per case is quadratic)
  const u32 SW_NONE = ~0u, SW_SHARED = ~1u;
  static thread_local Vec<u32> swFrom, swHits, swHit;
  u32 maxBlk = 0;
  for (Block* b : f->blocks)
    maxBlk = b->id + 1 > maxBlk ? b->id + 1 : maxBlk;
  swFrom.assign(maxBlk, SW_NONE);
  swHits.resize(maxBlk);
  swHit.resize(maxBlk);
  for (Block* p : f->blocks) {
    Inst* t = p->term();
    if (!t || t->op != Op::Switch)
      continue;
    for (u32 si = 1; si < p->succs.n && si < t->args.n; si++) {
      u32 s = p->succs[si]->id;
      if (swFrom[s] == SW_NONE) {
        swFrom[s] = p->id;
        swHits[s] = 0;
      } else if (swFrom[s] != p->id)
        swFrom[s] = SW_SHARED;
      swHits[s]++;
      swHit[s] = si;
    }
  }
  auto pushEq = [&](Block* b, Inst* x, i64 v) {
    // by the users that are no debug markers (-g must not change the code)
    u32 nu = 0;
    for (Inst* u : x->users)
      if (u->op != Op::DbgValue && ++nu > 16)
        break;
    if (x->id >= maxId || nu <= 1)
      return;
    if (nu <= 16) {
      bool any = false;
      for (Inst* u : x->users) {
        if (u->dead || u->op == Op::DbgValue || u->op == Op::BuildError)
          continue;
        if (u->op == Op::Phi) {
          for (u32 pk = 0; pk < u->args.n && pk < u->bb->preds.n; pk++)
            if (u->args[pk] == x && order[u->bb->preds[pk]->id] >= 0 && dominates(b, u->bb->preds[pk])) {
              any = true;
              break;
            }
          if (any)
            break;
          continue;
        }
        if (dominates(b, u->bb)) {
          any = true;
          break;
        }
        if (u->op == Op::Select && u->args.n == 3 && u->args[0] == x) {
          for (Inst* su : u->users)
            if (!su->dead && su->op == Op::Phi) {
              for (u32 pk = 0; pk < su->args.n && pk < su->bb->preds.n; pk++)
                if (su->args[pk] == u && order[su->bb->preds[pk]->id] >= 0 && dominates(b, su->bb->preds[pk])) {
                  any = true;
                  break;
                }
              if (any)
                break;
            }
          if (any)
            break;
        }
      }
      if (!any)
        return;
    }
    eqs.push(EqFact{x->id, eqSlotP[x->id], v});
    eqSlotP[x->id] = (i32)eqs.n - 1;
  };
  auto pushFact = [&](Inst* c, bool v) {
    fs.push(Fact{c, v});
    bumpFactCnt(factCntP, maxId, c, 1);
  };
  auto popFacts = [&](u32 mark) {
    while (fs.n > mark) {
      Inst* c = fs.back().c;
      fs.pop();
      bumpFactCnt(factCntP, maxId, c, -1);
    }
  };
  auto popEqs = [&](u32 mark) {
    while (eqs.n > mark) {
      EqFact e = eqs.back();
      eqs.pop();
      eqSlotP[e.id] = e.prev;
    }
  };
  auto hasFact = [&](Inst* x) { return x->id < maxId && factCntP[x->id] != 0; };
  auto enter = [&](Block* b) {
    u32 d = marks.n;
    marks.push(Mark{fs.n, eqs.n});
    if (d > 0 && b->preds.n) {
      Block* p = nullptr;
      bool uniq = true;
      for (Block* pr : b->preds) {
        if (order[pr->id] < 0 || dominates(b, pr))
          continue;
        if (p) {
          uniq = false;
          break;
        }
        p = pr;
      }
      Inst* q = uniq && p ? p->term() : nullptr;
      if (q && q->op == Op::CondBr && q->tgt[0] != q->tgt[1]) {
        auto recordCond = [&](auto&& self, Inst* cond, bool taken, u32 depth) -> void {
          if (cond->dead || cond->ty != IT_W || isC(cond))
            return;
          pushFact(cond, taken);
          if (!taken || bounds(cond).isBool())
            pushEq(b, cond, taken ? 1 : 0);
          if (!cond->imm && ((cond->op == Op::Eq && taken) || (cond->op == Op::Ne && !taken)) &&
              cond->args.n == 2 && cond->args[0]->ty == IT_W) {
            Inst *x = isC(cond->args[0]) ? cond->args[1] : cond->args[0],
                 *k = isC(cond->args[0]) ? cond->args[0] : cond->args[1];
            if (!isC(x) && isC(k))
              pushEq(b, x, k->imm);
          }
          if (depth < 4 && cond->args.n == 2 && ((!taken && cond->op == Op::Or) || (taken && cond->op == Op::And))) {
            self(self, cond->args[0], taken, depth + 1);
            self(self, cond->args[1], taken, depth + 1);
          }
        };
        recordCond(recordCond, q->args[0], q->tgt[0] == b, 0);
      } else if (q && q->op == Op::Switch && q->args.n > 1 && q->args[0]->ty == IT_W && !isC(q->args[0]) &&
                 p->succs.n && p->succs[0] != b) {
        u32 hits = 0, hit = 0;
        if (b->id < swFrom.n && swFrom[b->id] == p->id) {
          hits = swHits[b->id];
          hit = swHit[b->id];
        } else if (b->id >= swFrom.n || swFrom[b->id] == SW_SHARED)
          for (u32 si = 1; si < p->succs.n && si < q->args.n; si++)
            if (p->succs[si] == b) {
              hits++;
              hit = si;
            }
        if (hits == 1 && isC(q->args[hit]))
          pushEq(b, q->args[0], q->args[hit]->imm);
      }
    }
    u32 lo = d > 16 ? marks[d - 15].facts : 0;
    const Fact* fp = fs.p + lo;
    u32 nf = fs.n - lo;
    u32 j = 0;
    // a constant operand (a new one lands before i only in the entry block)
    auto setK = [&](Inst* i, u32 ai, i64 v) {
      setArg(i, ai, entryConst(f, i, v, IT_W));
      changed = true;
      while (b->insts[j] != i)
        j++;
    };
    for (; j < b->insts.n; j++) {
      Inst* i = b->insts[j];
      if (i->dead || !i->args.n)
        continue;
      Op op = i->op;
      if (!nf && !eqs.n && op != Op::LtU && op != Op::LeU && op != Op::Clz && op != Op::Ctz)
        continue;
      if (eqs.n && op != Op::Phi && op != Op::DbgValue && op != Op::BuildError) {
        for (u32 ai = 0; ai < i->args.n; ai++) {
          Inst* a = i->args[ai];
          if (a->ty != IT_W || isC(a) || a->id >= maxId)
            continue;
          i32 ei = eqSlotP[a->id];
          if (ei >= 0)
            setK(i, ai, eqs.p[ei].v);
        }
      }
      bool div = false, nonNeg = false, ucmp = false, cmp = false, cz = false, ext = false;
      switch (i->op) {
      case Op::DivS:
      case Op::RemS:
        div = isC(i->args[1]) && (i->imm == 32 ? (i32)i->args[1]->imm > 0 : i->args[1]->imm > 0);
        if (!div)
          continue;
        break;
      case Op::SExt:
      case Op::ZExt:
        if (i->ty != IT_W || i->imm <= 0 || (u32)i->imm >= M->wordBits)
          continue;
        ext = true;
        break;
      case Op::ShrA:
      case Op::Abs:
        if (i->ty != IT_W)
          continue;
        nonNeg = true;
        break;
      case Op::IToF:
        if (i->sign || i->args.n != 1 || i->args[0]->ty != IT_W)
          continue;
        nonNeg = true;
        break;
      case Op::LtU:
      case Op::LeU:
        if (i->args.n != 2 || i->args[0]->ty != IT_W)
          continue;
        ucmp = cmp = true;
        break;
      case Op::Eq:
      case Op::Ne:
      case Op::LtS:
      case Op::LeS:
        if (i->args.n != 2 || i->args[0]->ty != IT_W)
          continue;
        cmp = true;
        break;
      case Op::Clz:
      case Op::Ctz:
        if (i->sign || i->ty != IT_W)
          continue;
        cz = true;
        break;
      case Op::CondBr:
        if (i->tgt[0] == i->tgt[1] || isC(i->args[0]))
          continue;
        break;
      case Op::Select:
        if (isC(i->args[0]))
          continue;
        break;
      default: continue;
      }
      if (cz) {
        Inst* a = i->args[0];
        u64 mask = lowMask(i->imm);
        bool nz = a->op == Op::Or && a->args.n == 2 &&
                  ((isC(a->args[0]) && ((u64)a->args[0]->imm & mask)) ||
                   (isC(a->args[1]) && ((u64)a->args[1]->imm & mask)));
        if (!nz && nf && hasFact(a) && (i->imm == 32 || (u32)i->imm == M->wordBits)) {
          Inst zero{};
          zero.op = Op::Const;
          zero.ty = IT_W;
          i64 v = 0;
          u32 w = i->imm == 32 ? 32u : 0u;
          nz = decides(fp, nf, Op::Ne, a, &zero, w, v, true) && v;
        }
        if (nz) {
          i->sign = true;
          changed = true;
        }
        continue;
      }
      if (ucmp) {
        Inst* sum;
        i64 k, v = 0;
        bool sw;
        if (cmpConst(i->op, i->args[0], i->args[1], sum, k, sw)) {
          // IEEE-754: a dominating true ordered float comparison (or false FNe)
          // proves its float operands are non-NaN (f64 bits <= 0xfff0000000000000,
          // f32 bits <= 0xff800000), folding dominated NaN-box range guards.
          if (nf && !i->imm && sum->op == Op::Bitcast && sum->args.n == 1 && isFloatTy(sum->args[0]->ty) &&
              hasFact(sum->args[0])) {
            Inst* fv = sum->args[0];
            u64 hi = 0;
            if (fv->ty == IT_F64 && M->wordBits == 64)
              hi = 0xfff0000000000000ull;
            else if (fv->ty == IT_F32 && M->wordBits == 32)
              hi = 0xff800000ull;
            if (hi) {
              bool nonNan = false;
              for (u32 fi = 0; fi < nf; fi++) {
                const Fact& F = fp[fi];
                if (F.c->args.n == 2 && (F.c->args[0] == fv || F.c->args[1] == fv) &&
                    ((F.v && (F.c->op == Op::FEq || F.c->op == Op::FLt || F.c->op == Op::FLe)) ||
                     (!F.v && F.c->op == Op::FNe))) {
                  nonNan = true;
                  break;
                }
              }
              if (nonNan) {
                bool lt = i->op == Op::LtU;
                u64 u = (u64)k & wmask();
                if (sw ? (lt ? u >= hi : u > hi) : (lt ? u == 0 : false)) {
                  toConst(i, 0, IT_W);
                  changed = true;
                  continue;
                }
                if (sw ? (!lt && u == 0) : (lt ? u > hi : u >= hi)) {
                  toConst(i, 1, IT_W);
                  changed = true;
                  continue;
                }
              }
            }
          }
          // unsigned compare of zext_n(x) against c < 2^(n-1) (or <= 2^(n-1) for
          // strict z < c / c <= z) matches x directly when x is sign-extended from n bits
          if (!i->imm && sum->op == Op::ZExt && sum->imm > 0 && (u32)sum->imm < M->wordBits &&
              extendedFrom(sum->args[0], (u32)sum->imm, true)) {
            u64 ku = (u64)k & wmask(), half = 1ull << (sum->imm - 1);
            bool strict = (i->op == Op::LtU && !sw) || (i->op == Op::LeU && sw);
            if (strict ? ku <= half : ku < half) {
              setArg(i, sw ? 1 : 0, sum->args[0]);
              changed = true;
            }
          } else if (nf && (sum->op == Op::Add || sum->op == Op::Sub) && sum->ty == IT_W &&
                     (!sum->imm || (i->imm == 32 && sum->imm == 32))) {
            Inst* x = sum->op == Op::Add && isC(sum->args[0]) ? sum->args[1]
                      : isC(sum->args[1])                     ? sum->args[0]
                                                              : nullptr;
            if (x && !isC(x) && hasFact(x)) {
              i64 c = (x == sum->args[0] ? sum->args[1] : sum->args[0])->imm;
              u64 mask = i->imm == 32 ? 0xffffffffull : wmask();
              u64 lo2 = (sum->op == Op::Add ? 0ull - (u64)c : (u64)c) & mask, ku = (u64)k & mask;
              Inst loK{};
              loK.op = Op::Const, loK.ty = IT_W, loK.imm = (i64)lo2;
              if (lo2 && ku <= mask - lo2 && decides(fp, nf, Op::LtU, x, &loK, (u32)i->imm, v, true) && !v) {
                setArg(i, sw ? 1 : 0, x);
                setK(i, sw ? 0 : 1, canonW((i64)(lo2 + ku), M->wordBits));
              }
            }
          }
        }
      }
      if (!nf)
        continue;
      if (cmp) {
        auto argHasFact = [&](Inst* a) {
          if (hasFact(a))
            return true;
          if ((a->op == Op::And || a->op == Op::ShrL) && a->args.n == 2) {
            if (!isC(a->args[0]) && hasFact(a->args[0]))
              return true;
            if (a->op == Op::And && !isC(a->args[1]) && hasFact(a->args[1]))
              return true;
          }
          return false;
        };
        if (!argHasFact(i->args[0]) && !argHasFact(i->args[1]))
          continue;
        i64 v = 0;
        if (decides(fp, nf, i->op, i->args[0], i->args[1], (u32)i->imm, v, true)) {
          toConst(i, v, IT_W);
          changed = true;
        }
        continue;
      }
      if (ext) {
        Inst* a = i->args[0];
        if (!hasFact(a))
          continue;
        u32 bw = (u32)i->imm;
        i64 v = 0;
        if (i->op == Op::SExt) {
          Inst halfK{};
          halfK.op = Op::Const;
          halfK.ty = IT_W;
          halfK.imm = (i64)(1ull << (bw - 1));
          if ((bw == 32 && decides(fp, nf, Op::LtU, a, &halfK, 32, v, true) && v) ||
              (decides(fp, nf, Op::LtU, a, &halfK, 0, v, true) && v)) {
            i->op = Op::ZExt;
            changed = true;
          }
        } else {
          Inst fullK{};
          fullK.op = Op::Const;
          fullK.ty = IT_W;
          fullK.imm = (i64)(1ull << bw);
          if (decides(fp, nf, Op::LtU, a, &fullK, 0, v, true) && v) {
            replace(i, a);
            changed = true;
          }
        }
        continue;
      }
      if (div) {
        if (!hasFact(i->args[0]))
          continue;
        Inst zero{};
        zero.op = Op::Const;
        zero.ty = IT_W;
        i64 v = 0;
        if (decides(fp, nf, Op::LtS, i->args[0], &zero, (u32)i->imm, v, true) && !v) {
          i->op = i->op == Op::DivS ? Op::DivU : Op::RemU;
          changed = true;
        }
        continue;
      }
      if (nonNeg) {
        if (!hasFact(i->args[0]))
          continue;
        Inst zero{};
        zero.op = Op::Const;
        zero.ty = IT_W;
        i64 v = 0;
        if (decides(fp, nf, Op::LtS, i->args[0], &zero, 0, v, true) && !v) {
          if (i->op == Op::ShrA)
            i->op = Op::ShrL;
          else if (i->op == Op::IToF)
            i->sign = true;
          else
            replace(i, i->args[0]);
          changed = true;
        }
        continue;
      }
      Inst* c = i->args[0];
      i64 v = 0;
      bool known = false;
      if (hasFact(c)) {
        for (u32 fi = 0; fi < nf; fi++)
          if (fp[fi].c == c) {
            v = fp[fi].v;
            known = true;
            break;
          }
      }
      if (!known && !(isCmp(c->op) && (hasFact(c->args[0]) || hasFact(c->args[1])) &&
                      decides(fp, nf, c->op, c->args[0], c->args[1], (u32)c->imm, v, true)))
        continue;
      setK(i, 0, v);
    }
    // Substitute known edge equalities (and Select conditions) into successor Phis.
    if (eqs.n) {
      for (Block* s : b->succs) {
        if (!s->insts.n || (!s->insts[0]->dead && s->insts[0]->op != Op::Phi))
          continue;
        for (u32 pk = 0; pk < s->preds.n; pk++) {
          if (s->preds[pk] != b)
            continue;
          for (Inst* p : s->insts) {
            if (p->dead)
              continue;
            if (p->op != Op::Phi)
              break;
            Inst* a = p->args[pk];
            if (a->ty == IT_W && !isC(a) && a->id < maxId && eqSlotP[a->id] >= 0) {
              setArg(p, pk, entryConst(f, p, eqs.p[eqSlotP[a->id]].v, IT_W));
              changed = true;
            } else if (a->op == Op::Select && a->args.n == 3 && a->args[0]->ty == IT_W && !isC(a->args[0]) &&
                       a->args[0]->id < maxId && eqSlotP[a->args[0]->id] >= 0) {
              setArg(p, pk, eqs.p[eqSlotP[a->args[0]->id]].v ? a->args[1] : a->args[2]);
              changed = true;
            }
          }
        }
      }
    }
    // What b's own branch decides holds on its edges straight into a join, too
    if (Inst* t = b->term(); t && t->op == Op::CondBr && t->tgt[0] != t->tgt[1] && !isC(t->args[0])) {
      Inst* c = t->args[0];
      for (u32 tk = 0; tk < 2; tk++) {
        Block* s = t->tgt[tk];
        if (s->preds.n < 2)
          continue;
        u32 pk = 0;
        while (s->preds[pk] != b)
          pk++;
        for (Inst* p : s->insts) {
          if (p->dead || p->op == Op::DbgValue)
            continue;
          if (p->op != Op::Phi)
            break;
          Inst* a = p->args[pk];
          if (a->op == Op::Select && a->args.n == 3 && a->args[0] == c) {
            setArg(p, pk, a->args[1 + tk]);
            changed = true;
          } else if (a == c && c->ty == IT_W && (tk || bounds(c).isBool())) {
            setArg(p, pk, entryConst(f, p, !tk, IT_W));
            changed = true;
          }
        }
      }
    }
  };
  domWalk(enter, [&] {
    popFacts(marks.back().facts);
    popEqs(marks.back().eqs);
    marks.pop();
  });
  trimVec(marks);
  trimVec(eqs);
  trimVec(swFrom);
  trimVec(swHits);
  trimVec(swHit);
  trimVec(eqSlot);
  trimVec(factCnt);
  wKeep = false;
}

void Opt::thread() {
  if (f->blocks.n <= 1)
    return;
  if (threadBudget < 0) {
    threadBudget = 0;
    for (Block* b : f->blocks)
      for (Inst* i : b->insts)
        threadBudget += !i->dead && i->op != Op::DbgValue;
    threadBudget = 16 + threadBudget / 8;
    if (threadBudget > 256)
      threadBudget = 256;
  }
  bool domDirty = true;
  auto needDom = [&]() {
    if (domDirty) {
      dominators();
      domDirty = false;
    }
  };
  // A guard and a latch may both constrain the same loop phi. Translate
  // the comparison on every incoming edge, with linear total work.
  u32 phiEdges = f->blocks.n;
  auto phiDecides = [&](Inst* q, i64& result) {
    if (!isCmp(q->op) || q->args.n != 2 || q->args[0]->ty != IT_W)
      return false;
    Inst *x = q->args[0], *y = q->args[1];
    if (x->op != Op::Phi && y->op != Op::Phi)
      return false;
    needDom();
    if (x->op != Op::Phi || (y->op == Op::Phi && dominates(x->bb, y->bb)))
      std::swap(x, y);
    Block* h = x->bb;
    if (!h->preds.n || h->preds.n > phiEdges || order[q->bb->id] < 0)
      return false;
    // The other value must already be available on entry or itself a phi.
    if (!isC(y) && (y->bb == h ? y->op != Op::Phi : !dominates(y->bb, h)))
      return false;
    phiEdges -= h->preds.n;
    for (u32 k = 0; k < h->preds.n; k++) {
      i64 v;
      if (order[h->preds[k]->id] < 0 || !edgeDecides(h, k, q, v) || (k && v != result))
        return false;
      result = v;
    }
    return true;
  };
  struct ThreadPlan {
    Block *T, *p, *S;
  };
  Vec<ThreadPlan> plans;
  for (u32 bi = 0; bi < f->blocks.n; bi++) {
    Block* T = f->blocks[bi];
    Inst* t = T->term();
    if (!t || t->op != Op::CondBr || t->tgt[0] == t->tgt[1] || T == f->blocks[0])
      continue;
    i64 result = 0;
    if (phiDecides(t->args[0], result)) {
      toConst(t->args[0], result, IT_W);
      continue;
    }
    bool ok = true;
    u32 ops = 0, maxOps = M->size >= 2 ? 0 : M->size ? 1
                                                     : 4;
    for (Inst* i : T->insts) {
      if (i->dead || i == t || i->op == Op::Phi || i->op == Op::DbgValue)
        continue;
      if (!numberable(i) || ++ops > maxOps) {
        ok = false;
        break;
      }
    }
    if (!ok)
      continue;
    bool headerChecked = false;
    auto isHeader = [&]() {
      if (!headerChecked) {
        needDom();
        headerChecked = true;
        for (Block* p : T->preds)
          if (order[p->id] >= 0 && dominates(T, p))
            return true;
      }
      return false;
    };
    for (u32 k = T->preds.n; k-- > 0;) {
      Block* p = T->preds[k];
      Inst* pt = p->term();
      if (!pt || pt->op == Op::PatchJmp || (hasTgt(pt->op) && pt->tgt[0] == pt->tgt[1]) || p == T)
        continue;
      i64 v;
      bool exact;
      if (!edgeValue(T, k, t->args[0], v, exact, 0)) {
        if (threadBudget < (i32)ops || t->args[0]->args.n != 2)
          continue;
        if (isHeader())
          break;
        needDom();
        if (!edgeDecides(T, k, t->args[0], v))
          continue;
        threadBudget -= (i32)ops + 1;
      } else if (isHeader())
        break;
      plans.push(ThreadPlan{T, p, t->tgt[v ? 0 : 1]});
    }
  }
  Repair r(*this);
  Vec<Pair<Block*, Block*>> placed;
  for (ThreadPlan& pl : plans) {
    Block *T = pl.T, *p = pl.p, *S = pl.S;
    u32 k = UINT32_MAX;
    for (u32 i = 0; i < T->preds.n; i++)
      if (T->preds[i] == p) {
        k = i;
        break;
      }
    if (k == UINT32_MAX)
      continue;
    Inst* pt = p->term();
    if (!pt || (hasTgt(pt->op) && pt->tgt[0] == pt->tgt[1]) || p == T)
      continue;
    bool hasTS = false;
    for (Block* sp : S->preds)
      if (sp == T) {
        hasTS = true;
        break;
      }
    if (!hasTS)
      continue;
    threadEdge(T, k, S, &r, &placed);
    changed = true;
  }
  if (!placed.n)
    return;
  domDirty = true;
  // the new blocks from the end to right after their predecessors
  Vec<Block*> bs;
  Vec<u32> next;
  u32 nb = f->blocks.n;
  next.assign(nb, ~0u);
  bs.reserve(nb);
  for (u32 k = 0; k < nb; k++) {
    f->blocks[k]->id = k;
    bs.push(f->blocks[k]);
  }
  for (const Pair<Block*, Block*>& e : placed) {
    next[e.second->id] = next[e.first->id];
    next[e.first->id] = e.second->id;
  }
  f->blocks.clear();
  for (u32 k = 0; k < nb - placed.n; k++)
    for (u32 b = k; b != ~0u; b = next[b])
      f->blocks.push(bs[b]);
  for (u32 k = 0; k < nb; k++)
    f->blocks[k]->id = k;
}

// With no successor, copy the return directly into its jumping predecessor.
void Opt::threadEdge(Block* T, u32 k, Block* S, Repair* r, Vec<Pair<Block*, Block*>>* placed) {
  Block* p = T->preds[k];
  Block* Tp = S ? f->newBlock(T, true, true) : p;
  if (!S)
    kill(p->term());
  if (!++stamp) {
    seenAt.fill(0);
    stamp = 1;
  }
  u32 mark = stamp;
  Vec<Inst*>& map = scrInsts;
  if (map.n < f->nextId)
    map.resize(f->nextId);
  if (seenAt.n < f->nextId)
    seenAt.resize(f->nextId);
  auto has = [&](u32 id) { return id < seenAt.n && seenAt[id] == mark; };
  for (Inst* i : T->insts)
    if (!i->dead && i->op == Op::Phi) {
      seenAt[i->id] = mark;
      map[i->id] = i->args[k];
    }
  auto mapped = [&](Inst* a) { return has(a->id) && a->bb == T ? map[a->id] : a; };
  for (Inst* i : T->insts) {
    if (i->dead || i->op == Op::Phi || (S && i == T->term()))
      continue;
    Inst* c = f->newInst(i->op, i->ty, Tp, i->loc);
    irCopyMeta(c, i);
    c->imm = i->imm;
    for (Inst* a : i->args)
      addArg(c, mapped(a));
    Tp->insts.push(c);
    seenAt[i->id] = mark;
    map[i->id] = c;
  }
  if (!S) {
    removeEdge(f, p, T);
    return;
  }
  Inst* j = f->newInst(Op::Br, IT_VOID, Tp, T->term()->loc);
  j->tgt[0] = S;
  Tp->insts.push(j);
  // S's phis take the values that came from T
  u32 ts = 0;
  while (S->preds[ts] != T)
    ts++;
  for (Inst* x : S->insts)
    if (!x->dead && x->op == Op::Phi)
      addArg(x, mapped(x->args[ts]));
  S->preds.push(Tp);
  Tp->succs.push(S);
  // p's edge moves from T to Tp
  moveEdge(f, p, T, Tp);
  placed->push(Pair<Block*, Block*>{p, Tp});
  // T without a way in left: so is what only it reached, whose edges go
  // before the repair walks predecessors
  if (!T->preds.n)
    cutFrom(f, T, p);
  // T's values now also come from Tp
  for (Inst* i : T->insts)
    if (!i->dead && i != T->term() && has(i->id) && map[i->id])
      r->copied(T, i, Tp, map[i->id]);
}

RIVR_NOINLINE bool Opt::dfaKnown(DfaPath& d, Inst* x, i64& v) {
  if (isC(x) && !isFloatTy(x->ty)) {
    v = x->imm;
    return true;
  }
  if (x->id < d.known.n && d.known[x->id]) {
    v = d.val[x->id];
    return true;
  }
  if (x == d.state && !d.stateGone) {
    v = d.stateV;
    return true;
  }
  return false;
}

void Opt::dfaSet(DfaPath& d, Inst* x, i64 v) {
  d.val[x->id] = v;
  d.known[x->id] = 1;
  d.setVals.push(x);
}

// the path continues into b from 'from'; true once the switch X is decided
RIVR_NOINLINE bool Opt::dfaSearch(DfaPath& d, Block* from, Block* b, Block* X) {
  const u32 DFA_STEPS = 256;
  if (++d.steps > DFA_STEPS)
    return false;
  if (d.self && d.canReachX[b->id] != d.reachGen)
    return false;
  if (d.on[b->id] || d.blocks.n >= DFA_PATH)
    return false;
  u32 pk = 0, edges = 0;
  for (u32 k = 0; k < b->preds.n; k++)
    if (b->preds[k] == from) {
      if (!edges)
        pk = k;
      edges++;
    }
  if (edges != 1)
    return false;
  d.blocks.push(b);
  d.open.push(0);
  d.on[b->id] = 1;
  u32 setMark = d.setVals.n;
  u32 added = 0;
  bool ok = true, gone = false;
  Inst* t = b->term();
  // the phis take their values together
  SmallVec<Pair<Inst*, i64>, 8> phis;
  for (Inst* i : b->insts) {
    i64 a;
    if (i->op != Op::Phi)
      break;
    if (!i->dead && i->ty == IT_W && dfaKnown(d, i->args[pk], a))
      phis.push({i, a});
  }
  for (const Pair<Inst*, i64>& p : phis)
    dfaSet(d, p.first, p.second);
  for (Inst* i : b->insts) {
    if (i->dead || i->op == Op::DbgValue)
      continue;
    if (isVecTy(i->ty) || i->op == Op::VLen) {
      ok = false;
      break;
    }
    i64 a, c, r;
    if (i->op == Op::Phi) {
      if (!d.known[i->id] && i == d.state && !d.stateGone)
        gone = d.stateGone = true;
      continue;
    }
    if (i == t || isC(i))
      continue;
    if (i->ty == IT_W && !(i->args.n && isFloatTy(i->args[0]->ty))) {
      if (binary(i->op) && dfaKnown(d, i->args[0], a) && dfaKnown(d, i->args[1], c) &&
          foldBinary(i->op, i->args[0]->ty, a, c, M->wordBits, r, (u32)i->imm)) {
        dfaSet(d, i, r);
        continue;
      }
      if (unary(i->op) && dfaKnown(d, i->args[0], a) && foldUnary(i->op, i->ty, i->args[0]->ty, a, i->imm, i->sign, M->wordBits, r)) {
        dfaSet(d, i, r);
        continue;
      }
      if (i->op == Op::Select && dfaKnown(d, i->args[0], a) && dfaKnown(d, i->args[a ? 1 : 2], r)) {
        dfaSet(d, i, r);
        continue;
      }
    }
    added++;
    if (d.insts + added > DFA_INSTS) {
      ok = false;
      break;
    }
  }
  d.insts += added;
  i64 c;
  if (ok && d.insts <= DFA_INSTS && t) {
    if (b == X) {
      if (dfaKnown(d, t->args[0], c) && (!d.self || decided(t, c) == d.blocks[0])) {
        d.target = decided(t, c);
        return true;
      }
    } else if (t->op == Op::Br) {
      if (dfaSearch(d, b, t->tgt[0], X))
        return true;
    } else if (t->op == Op::CondBr || t->op == Op::Switch) {
      if (dfaKnown(d, t->args[0], c)) {
        Block* to = decided(t, c);
        if (dfaSearch(d, b, to, X))
          return true;
        if (!d.self && t->op == Op::CondBr && !d.on[to->id]) {
          d.target = to;
          return true;
        }
      } else if (t->op == Op::CondBr && t->tgt[0] != t->tgt[1]) {
        d.open.back() = 1;
        if (dfaSearch(d, b, t->tgt[0], X) || dfaSearch(d, b, t->tgt[1], X))
          return true;
      }
    }
  }
  d.insts -= added;
  if (gone)
    d.stateGone = false;
  for (u32 k = setMark; k < d.setVals.n; k++)
    d.known[d.setVals[k]->id] = 0;
  d.setVals.resize(setMark);
  d.on[b->id] = 0;
  d.blocks.pop();
  d.open.pop();
  return false;
}

// P's edge into the path goes to a copy of it ending in a jump to target
void Opt::dfaClone(Block* P, DfaPath& d) {
  u32 n = d.blocks.n;
  Vec<Block*> cl;
  for (u32 i = 0; i < n; i++)
    cl.push(f->newBlock(d.blocks[i], true, false));
  Vec<Inst*>& map = d.map;
  if (map.n < f->nextId)
    map.resize(f->nextId);
  auto mapped = [&](Inst* a) { return a->id < map.n && map[a->id] ? map[a->id] : a; };
  auto predIdx = [](Block* b, Block* p) { u32 k = 0; while (b->preds[k] != p) k++; return k; };
  auto edge = [&](Block* from, Block* orig, Block* to) {
    // to's phis take what orig's edge into it carries
    u32 k = predIdx(to, orig);
    for (Inst* x : to->insts)
      if (!x->dead && x->op == Op::Phi)
        addArg(x, mapped(x->args[k]));
    from->succs.push(to);
    to->preds.push(from);
  };
  // A phi of the path may take the value an instruction of the path had
  // before this pass through it (r = pos, then pos steps). The copy defines
  // that instruction anew, and its repair would rewrite the plain use to
  // the new value: the old one gets a phi of its own at the copy's entry
  Vec<Pair<Inst*, Inst*>> olds;
  auto old = [&](Inst* v) -> Inst* {
    bool path = false;
    for (Block* x : d.blocks)
      path |= x == v->bb;
    if (!path || isC(v))
      return v;
    for (Pair<Inst*, Inst*>& o : olds)
      if (o.first == v)
        return o.second;
    Inst* ph = f->emitAt(cl[0], 0, Op::Phi, v->ty, v->loc);
    olds.push(makePair(v, ph));
    return ph;
  };
  Vec<Inst*> vals;
  for (u32 i = 0; i < n; i++) {
    Block *b = d.blocks[i], *c = cl[i];
    u32 pk = predIdx(b, i ? d.blocks[i - 1] : P);
    // the phis take their values together
    vals.clear();
    for (Inst* x : b->insts)
      if (!x->dead && x->op == Op::Phi) {
        Inst* v = mapped(x->args[pk]);
        vals.push(v == x ? v : old(v));
      }
    u32 nv = 0;
    for (Inst* x : b->insts)
      if (!x->dead && x->op == Op::Phi)
        map[x->id] = vals[nv++];
    Inst* t = b->term();
    for (Inst* x : b->insts) {
      if (x->dead || x->op == Op::Phi || x == t)
        continue;
      Inst* y = f->newInst(x->op, x->ty, c, x->loc);
      irCopyMeta(y, x);
      y->imm = x->imm;
      for (Inst* a : x->args)
        addArg(y, mapped(a));
      c->insts.push(y);
      map[x->id] = y;
    }
    Block* next = i + 1 < n ? d.blocks[i + 1] : nullptr;
    // a path from the switch back to its case loops in the copy
    Block* last = d.self ? cl[0] : d.target;
    Inst* j = f->newInst(Op::Br, IT_VOID, c, t->loc);
    // The values known now include the next lap's phis: not what the
    // search knew at the branch
    bool cond = next && d.open[i];
    if (cond) {
      // an undecided branch: the path's side continues in the copy
      j->op = Op::CondBr;
      addArg(j, mapped(t->args[0]));
      for (u32 q = 0; q < countof(j->tgt); q++)
        j->tgt[q] = t->tgt[q] == next ? cl[i + 1] : t->tgt[q];
    } else {
      j->op = Op::Br;
      j->tgt[0] = next ? cl[i + 1] : last;
    }
    c->insts.push(j);
    for (u32 q = 0; q < (cond ? 2u : 1u); q++) {
      Block* to = j->tgt[q];
      bool copy = false;
      for (Block* x : cl)
        copy |= x == to;
      if (copy) {
        c->succs.push(to);
        to->preds.push(c);
      } else
        edge(c, b, to);
    }
  }
  u32 at = 0;
  while (f->blocks[at] != P)
    at++;
  u32 oldN = f->blocks.n, pos = at + 1;
  f->blocks.resize(oldN + n);
  dfaMade.resize(oldN + n);
  if (pos < oldN) {
    memmove(f->blocks.p + pos + n, f->blocks.p + pos, (oldN - pos) * sizeof(Block*));
    memmove(dfaMade.p + pos + n, dfaMade.p + pos, (oldN - pos) * sizeof(u8));
  }
  for (u32 i = 0; i < n; i++) {
    f->blocks[pos + i] = cl[i];
    dfaMade[pos + i] = 1;
  }
  moveEdge(f, P, d.blocks[0], cl[0]);
  // an old value at the copy's entry: the instruction from P, after a lap
  // of the copy's own loop what the lap made of it
  for (Pair<Inst*, Inst*>& o : olds)
    for (Block* p : cl[0]->preds)
      addArg(o.second, p == P ? o.first : mapped(o.first));
  // the path's values now also come from the copies
  Repair& r = d.repair;
  r.numbered = false;
  for (u32 i = 0; i < n; i++)
    for (Inst* x : d.blocks[i]->insts) {
      if (x->id >= map.n || !map[x->id])
        continue;
      Inst* mx = map[x->id];
      map[x->id] = nullptr;
      if (!x->dead && x != d.blocks[i]->term() && mx != x)
        r.copied(d.blocks[i], x, cl[i], mx);
    }
}

bool Opt::dfaThread() {
  Vec<Block*> switches;
  for (Block* X : f->blocks) {
    Inst* t = X->term();
    if (t && t->op == Op::Switch && t->args[0]->op == Op::Phi)
      switches.push(X);
  }
  if (!switches.n)
    return false;
  u32 grown = 0, ops = 0;
  bool any = false;
  dfaMade.assign(f->blocks.n, 0);
  for (Block* b : f->blocks)
    for (Inst* i : b->insts)
      ops += !i->dead && i->op != Op::Phi && i->op != Op::DbgValue && !isC(i);
  const u32 cap = ops > 1024u ? 256u : 512u;
  const u32 budget = ops * 2 < cap ? ops * 2 : cap;
  const u32 DFA_TOTAL_STEPS = 16384;
  u32 totalSteps = 0;
  DfaPath d(*this);
  Vec<u8> reach;
  auto clearOn = [&]() {
    for (Block* blk : d.blocks)
      d.on[blk->id] = 0;
  };
  auto clearKnown = [&]() {
    d.blocks.clear();
    d.open.clear();
    for (Inst* x : d.setVals)
      d.known[x->id] = 0;
    d.setVals.clear();
    d.insts = 0;
    d.target = nullptr;
    d.state = nullptr;
    d.stateV = 0;
    d.stateGone = false;
    d.self = false;
  };
  for (bool again = true; again && grown < budget && totalSteps < DFA_TOTAL_STEPS;) {
    again = false;
    for (u32 k = 0; k < f->blocks.n; k++)
      f->blocks[k]->id = k;
    if (d.on.n < f->blocks.n)
      d.on.resize(f->blocks.n);
    if (d.canReachX.n < f->blocks.n)
      d.canReachX.resize(f->blocks.n);
    if (d.val.n < f->nextId)
      d.val.resize(f->nextId);
    if (d.known.n < f->nextId)
      d.known.resize(f->nextId);
    for (u32 si = 0; si < switches.n && grown < budget && totalSteps < DFA_TOTAL_STEPS; si++) {
      Block* X = switches[si];
      Inst* t = X->term();
      if (!t || t->op != Op::Switch || t->args[0]->op != Op::Phi)
        continue;
      bool siChanged = false;
      // a state changes in the switch's loop; a constant from before the
      // loop would save one dispatch for its copy of the way there
      reach.assign(f->blocks.n, 0);
      Vec<Block*>& bfs = scrBlocks;
      bfs.clear();
      bfs.push(X);
      for (u32 q = 0; q < bfs.n; q++)
        for (Block* n : bfs[q]->succs)
          if (!reach[n->id]) {
            reach[n->id] = 1;
            bfs.push(n);
          }
      if (!reach[t->args[0]->bb->id])
        continue;
      // the state's phis, and the constants on edges into them
      Vec<Inst*> web;
      web.push(t->args[0]);
      for (u32 w = 0; w < web.n && web.n < 64; w++)
        for (Inst* a : web[w]->args)
          if (a->op == Op::Phi && a->ty == IT_W) {
            bool seen = false;
            for (Inst* x : web)
              seen |= x == a;
            if (!seen)
              web.push(a);
          }
      bool haveReach = false;
      // a case edge whose path keeps the state: the case's own loop
      for (u32 k = 1; k < t->args.n && !siChanged && totalSteps < DFA_TOTAL_STEPS; k++) {
        Block* T = X->succs[k];
        u32 edges = 0;
        for (Block* x : X->succs)
          edges += x == T;
        if (edges != 1 || T == X || dfaMade[T->id])
          continue;
        if (!haveReach) {
          // backward BFS from X to prune self-loops that cannot reach X
          if (!++d.reachGen) {
            d.canReachX.fill(0);
            d.reachGen = 1;
          }
          Vec<Block*>& bfs = scrBlocks;
          bfs.clear();
          d.canReachX[X->id] = d.reachGen;
          bfs.push(X);
          for (u32 q = 0; q < bfs.n; q++)
            for (Block* p : bfs[q]->preds)
              if (d.canReachX[p->id] != d.reachGen) {
                d.canReachX[p->id] = d.reachGen;
                bfs.push(p);
              }
          haveReach = true;
        }
        d.state = t->args[0];
        d.stateV = t->args[k]->imm;
        d.self = true;
        d.steps = 0;
        bool found = dfaSearch(d, X, T, X);
        totalSteps += d.steps;
        clearOn();
        if (found && grown + d.insts <= budget) {
          grown += d.insts;
          dfaClone(X, d);
          siChanged = again = any = changed = true;
        }
        clearKnown();
      }
      for (u32 w = 0; w < web.n && !siChanged && totalSteps < DFA_TOTAL_STEPS; w++) {
        Inst* phi = web[w];
        Block* B = phi->bb;
        for (u32 k = 0; k < phi->args.n && !siChanged && totalSteps < DFA_TOTAL_STEPS; k++) {
          if (!isC(phi->args[k]))
            continue;
          Block* P = B->preds[k];
          Inst* pt = P->term();
          if (P == B || !reach[P->id] || !pt || (pt->op == Op::CondBr && pt->tgt[0] == pt->tgt[1]) || pt->op == Op::Switch)
            continue;
          d.on[P->id] = 1;
          d.steps = 0;
          bool found = dfaSearch(d, P, B, X);
          totalSteps += d.steps;
          d.on[P->id] = 0;
          clearOn();
          if (found && grown + d.insts <= budget) {
            grown += d.insts;
            dfaClone(P, d);
            siChanged = again = any = changed = true;
          }
          clearKnown();
        }
      }
      if (siChanged) {
        for (u32 k = 0; k < f->blocks.n; k++)
          f->blocks[k]->id = k;
        if (d.on.n < f->blocks.n)
          d.on.resize(f->blocks.n);
        if (d.canReachX.n < f->blocks.n)
          d.canReachX.resize(f->blocks.n);
        if (d.val.n < f->nextId)
          d.val.resize(f->nextId);
        if (d.known.n < f->nextId)
          d.known.resize(f->nextId);
      }
    }
  }
  return any;
}

// --- demanded bits ---

// low bits of operand k that user u needs, given its own demand du
u32 Opt::needs(Inst* u, u32 k, u32 du) {
  u32 W = M->wordBits;
  switch (u->op) {
  case Op::Add:
  case Op::Sub:
  case Op::Mul:
  case Op::Or:
  case Op::Xor:
  case Op::Not:
  case Op::Neg:
  case Op::Phi:
    return du;
  // result bits below du of x << c read x's bits below du - c
  case Op::Shl:
    if (k)
      return W;
    return isC(u->args[1]) && (u64)u->args[1]->imm < W ? (du > (u32)u->args[1]->imm ? du - (u32)u->args[1]->imm : 0) : du;
  // result bits below du of x >> c read x's bits below c + du (ShrA
  // copies x's sign bit only past the word)
  case Op::ShrL:
  case Op::ShrA:
    if (k || !isC(u->args[1]) || (u64)u->args[1]->imm >= W)
      return W;
    return du + (u32)u->args[1]->imm < W ? du + (u32)u->args[1]->imm : W;
  // a rotate count is taken modulo the width
  case Op::RotL:
  case Op::RotR: return k ? (u->imm == 64 ? 6 : u->imm == 32 ? 5
                                            : u->imm == 16   ? 4
                                                             : 3)
                          : (u32)u->imm;
  case Op::SExt:
  case Op::ZExt: return du < u->imm ? du : (u32)u->imm;
  case Op::Bswap:
  case Op::Clz:
  case Op::Ctz:
  case Op::Popcnt:
  case Op::BitRev:
  case Op::Clmul:
  case Op::ClmulH:
  case Op::UAddSat: return (u32)u->imm;
  case Op::Crc32: return k ? u->size * 8u : 32u;
  case Op::DivS:
  case Op::DivU:
  case Op::RemS:
  case Op::RemU: return u->imm ? (u32)u->imm : W;
  case Op::Select: return k ? du : W;
  case Op::Eq:
  case Op::Ne:
  case Op::LtS:
  case Op::LeS:
  case Op::LtU:
  case Op::LeU: return u->imm ? (u32)u->imm : W;
  // an address counts modulo 2^ptrBits
  case Op::Load:
  case Op::LoadTrap: return M->ptrBits;
  case Op::Store:
  case Op::StoreTrap: return k ? u->size * 8u : M->ptrBits;
  case Op::Ret: return !k && f->abi.retBits ? f->abi.retBits : W;
  case Op::Call:
  case Op::CallInd: {
    bool ind = u->op == Op::CallInd;
    const Vec<u8>& bits = ind ? M->sigs[(u32)u->imm].argBits : M->funcs[(u32)u->imm]->abi.argBits;
    // (a legalized call's arguments are words, not the signature's)
    return k >= ind && bits.n == u->args.n - ind && bits[k - ind] ? bits[k - ind] : W;
  }
  case Op::And: {
    Inst* m = u->args[1 - k];
    if (!isC(m) || m->imm < 0)
      return du;
    u32 n = m->imm ? 64u - (u32)__builtin_clzll((u64)m->imm) : 0u;
    return n < du ? n : du;
  }
  case Op::Bitcast: return u->ty == IT_F32 ? 32 : u->ty == IT_F16 ? 16
                                                                  : W;
  case Op::VPack:
  case Op::VSplat: {
    u32 b = isVecTy(u->ty) && !isVecFloat(u->ty) ? laneBytes(u->ty) * 8u : W;
    return b < W ? b : W;
  }
  // (the masks of lanes have up to 64 bits)
  case Op::VMach: return u->imm >> 12 & 1 || u->imm >> 32 ? W : std::min(W, 32u);
  case Op::DbgValue: return 0;
  default: return W;
  }
}

// Narrow values are kept sign or zero extended in registers. An extension
// whose users only read the bits it keeps is removed, so narrow arithmetic
// runs at word width and is extended where a full value is needed.
void Opt::setZeroAbove() {
  if (zeroEpoch == irEpoch)
    return;
  u32 W = M->wordBits;
  for (Block* bb : f->blocks)
    for (Inst* i : bb->insts) {
      if (i->dead || i->ty != IT_W)
        continue;
      ValBounds v = bounds(i);
      u8 u = v.u < W ? v.u : 0, s = v.s < W ? v.s : 0;
      i->touched |= u != i->zeroAbove || s != i->signBits;
      i->zeroAbove = u;
      i->signBits = s;
    }
  zeroEpoch = irEpoch;
}

RIVR_NOINLINE void Opt::narrow() {
  u32 W = M->wordBits;
  Vec<u8>& dem = scrDem;
  dem.resize(f->nextId);
  if (dem.n)
    memset(dem.p, 0, dem.n);
  // push-based backward worklist: seeded from non-IT_W and side-effecting/trapping roots
  Vec<Inst*>& wl = scrInsts;
  wl.clear();
  wl.reserve(f->nextId);
  Vec<u8>& queued = scrByte;
  queued.resize(f->nextId);
  if (queued.n)
    memset(queued.p, 0, queued.n);
  u8* demP = dem.p;
  u8* queuedP = queued.p;
  static thread_local Vec<Inst*> cands, narrowList;
  cands.clear();
  narrowList.clear();
  bool hasSExt = false, hasExt = false, hasNarrow = false;
  auto skipLeaf = [](Op op) { return op == Op::Const || op == Op::Slot || op == Op::Global || op == Op::Func; };
  auto pushArg = [W, demP, queuedP, &wl, &hasNarrow, &skipLeaf](Inst* a, u32 n) {
    if (n <= demP[a->id] || a->dead || a->ty != IT_W)
      return;
    if (n < W) {
      hasNarrow = true;
      if (!demP[a->id])
        narrowList.push(a);
    }
    demP[a->id] = (u8)n;
    if (!skipLeaf(a->op) && !queuedP[a->id]) {
      queuedP[a->id] = 1;
      wl.p[wl.n++] = a;
    }
  };
  auto pushUser = [this, W, demP, &pushArg](Inst* u, u32 du) {
    Inst** ap = u->args.p;
    u32 na = u->args.n;
    Op op = u->op;
    if (op == Op::Add || op == Op::Sub || op == Op::Mul || op == Op::Or || op == Op::Xor || op == Op::Not ||
        op == Op::Neg || op == Op::Phi) {
      if (!du)
        return;
      for (u32 k = 0; k < na; k++) {
        Inst* a = ap[k];
        if (a->ty == IT_W && du > demP[a->id])
          pushArg(a, du);
      }
      return;
    }
    if (op == Op::Store || op == Op::StoreTrap) {
      if (na >= 1 && ap[0]->ty == IT_W && demP[ap[0]->id] < M->ptrBits)
        pushArg(ap[0], M->ptrBits);
      if (na >= 2 && ap[1]->ty == IT_W) {
        u32 n = u->size * 8u;
        if (n > demP[ap[1]->id])
          pushArg(ap[1], n);
      }
      return;
    }
    if (op == Op::Load || op == Op::LoadTrap) {
      if (demP[ap[0]->id] < M->ptrBits)
        pushArg(ap[0], M->ptrBits);
      return;
    }
    if (op == Op::CondBr || op == Op::Switch || op == Op::Syscall || op == Op::VLoad || (isCmp(op) && !u->imm)) {
      for (u32 k = 0; k < na; k++) {
        Inst* a = ap[k];
        if (a->ty == IT_W && demP[a->id] < W)
          pushArg(a, W);
      }
      return;
    }
    if (isCmp(op)) {
      u32 n = (u32)u->imm;
      for (u32 k = 0; k < na; k++) {
        Inst* a = ap[k];
        if (a->ty == IT_W && n > demP[a->id])
          pushArg(a, n);
      }
      return;
    }
    if (op == Op::SExt || op == Op::ZExt) {
      u32 n = du < (u32)u->imm ? du : (u32)u->imm;
      if (na && ap[0]->ty == IT_W && n > demP[ap[0]->id])
        pushArg(ap[0], n);
      return;
    }
    if (op == Op::Select && na == 3) {
      if (ap[0]->ty == IT_W && demP[ap[0]->id] < W)
        pushArg(ap[0], W);
      if (du) {
        if (ap[1]->ty == IT_W && du > demP[ap[1]->id])
          pushArg(ap[1], du);
        if (ap[2]->ty == IT_W && du > demP[ap[2]->id])
          pushArg(ap[2], du);
      }
      return;
    }
    if (op == Op::And && na == 2) {
      if (!du)
        return;
      for (u32 k = 0; k < 2; k++) {
        Inst* a = ap[k];
        if (a->ty != IT_W || demP[a->id] >= du)
          continue;
        Inst* m = ap[1 - k];
        u32 n = du;
        if (isC(m) && m->imm >= 0) {
          u32 mb = m->imm ? 64u - (u32)__builtin_clzll((u64)m->imm) : 0u;
          if (mb < n)
            n = mb;
        }
        if (n > demP[a->id])
          pushArg(a, n);
      }
      return;
    }
    if (op == Op::Call || op == Op::CallInd) {
      bool ind = op == Op::CallInd;
      const Vec<u8>& bits = ind ? M->sigs[(u32)u->imm].argBits : M->funcs[(u32)u->imm]->abi.argBits;
      bool hasBits = bits.n == na - ind;
      for (u32 k = 0; k < na; k++) {
        Inst* a = ap[k];
        if (a->ty != IT_W || demP[a->id] >= W)
          continue;
        u32 n = (k >= ind && hasBits && bits[k - ind]) ? bits[k - ind] : W;
        if (n > demP[a->id])
          pushArg(a, n);
      }
      return;
    }
    if (op == Op::Ret) {
      u32 n0 = f->abi.retBits ? f->abi.retBits : W;
      for (u32 k = 0; k < na; k++) {
        Inst* a = ap[k];
        if (a->ty != IT_W)
          continue;
        u32 n = k ? W : n0;
        if (n > demP[a->id])
          pushArg(a, n);
      }
      return;
    }
    for (u32 k = 0; k < na; k++) {
      Inst* a = ap[k];
      if (a->ty == IT_W && demP[a->id] < W) {
        u32 n = needs(u, k, du);
        if (n > demP[a->id])
          pushArg(a, n);
      }
    }
  };
  for (Block* bb : f->blocks)
    for (Inst* i : bb->insts) {
      if (i->dead)
        continue;
      Op op = i->op;
      if (op == Op::DbgValue)
        continue;
      if (i->ty != IT_W) {
        if (i->args.n)
          pushUser(i, W);
        continue;
      }
      if (i->lowBits)
        i->lowBits = 0;
      if (op == Op::SExt || op == Op::ZExt || (op == Op::And && (isC(i->args[0]) || isC(i->args[1])))) {
        if (op == Op::SExt)
          hasSExt = true;
        if (op == Op::SExt || op == Op::ZExt)
          hasExt = true;
        hasNarrow = true;
        cands.push(i);
      } else if (op == Op::Or || op == Op::Xor) {
        cands.push(i);
      } else if (!hasNarrow &&
                 ((op == Op::Shl && isC(i->args[1]) && (u64)i->args[1]->imm > 0 && (u64)i->args[1]->imm < W) ||
                  op == Op::RotL || op == Op::RotR || op == Op::Crc32 ||
                  ((op == Op::Bswap || op == Op::Clz || op == Op::Ctz || op == Op::Popcnt || op == Op::BitRev ||
                    op == Op::Clmul || op == Op::ClmulH || op == Op::UAddSat || op == Op::DivS || op == Op::DivU ||
                    op == Op::RemS || op == Op::RemU || isCmp(op)) &&
                   i->imm && (u64)i->imm < W))) {
        hasNarrow = true;
      }
      if (i->args.n && (!isPure(op) || i->vol || op == Op::Load || op == Op::LoadTrap || op == Op::VLoad || op == Op::DivS || op == Op::DivU ||
                        op == Op::RemS || op == Op::RemU))
        pushUser(i, 0);
    }
  auto propagate = [&]() {
    while (wl.n) {
      Inst* u = wl.p[--wl.n];
      queuedP[u->id] = 0;
      if (u->args.n)
        pushUser(u, demP[u->id]);
    }
  };
  if (hasNarrow)
    propagate();
  // a user that reads only bits an extension or a mask keeps takes its
  // operand (per use; markers keep the extended value)
  if (hasNarrow && cands.n) {
    static thread_local Vec<Inst*> us;
    for (Inst* a : cands) {
      if (a->dead || !a->users.n)
        continue;
      us.resize(a->users.n);
      memcpy(us.p, a->users.p, (size_t)a->users.n * sizeof(Inst*));
      bool former = false;
      for (Inst* u : us) {
        if (u->dead || u->op == Op::DbgValue || u->id >= dem.n)
          continue;
        u32 du = u->ty == IT_W ? demP[u->id] : W, uses = 0;
        for (Inst* x : u->args)
          uses += x == a;
        for (u32 k = 0; k < u->args.n; k++) {
          if (u->args[k] != a)
            continue;
          u32 n = needs(u, k, du);
          if (n >= W)
            continue;
          Inst* x = nullptr;
          if ((a->op == Op::SExt || a->op == Op::ZExt) && n <= a->imm)
            x = a->args[0];
          else if (a->op == Op::And)
            for (u32 j = 0; j < 2 && !x; j++) {
              Inst* m = a->args[1 - j];
              if (isC(m) && ((u64)m->imm & lowMask(n)) == lowMask(n))
                x = a->args[j];
            }
          else if (a->op == Op::Or || a->op == Op::Xor) {
            u64 lm = lowMask(n);
            for (u32 j = 0; j < 2 && !x; j++)
              if ((knownZeroBits(a->args[1 - j], W) & lm) == lm)
                x = a->args[j];
          }
          if (x && x->ty == IT_W) {
            setArg(u, k, x, uses > 1);
            former |= uses == 1;
            changed = true;
          }
        }
      }
      if (former)
        removeFormerUsers(a);
    }
    trimVec(us);
  }
  bool needSign = false;
  if (hasSExt)
    for (Inst* i : cands)
      if (!i->dead && i->op == Op::SExt && demP[i->id] > i->imm && i->args[0]->ty == IT_W &&
          i->args[0]->op != Op::Load && i->args[0]->op != Op::LoadTrap) {
        needSign = true;
        break;
      }
  // a value that is the sign extension of its low bits already (of loads:
  // loadExtends, so narrowLoads keeps their sign); its operands then feed
  // the extension's users: their demanded bits are propagated again
  if (needSign) {
    // (an extension replaced by its operand keeps every value and its bounds)
    bool keep = wKeep;
    syncBounds();
    wKeep = true;
    queued.resize(f->nextId);
    queuedP = queued.p;
    if (queued.n)
      memset(queuedP, 0, queued.n);
    for (Inst* i : cands) {
      Inst* x = i->dead || i->op != Op::SExt ? nullptr : i->args[0];
      if (!x || demP[i->id] <= i->imm || x->ty != IT_W ||
          ((x->op == Op::Load || x->op == Op::LoadTrap) && (x->sign || x->size * 8u >= (u32)i->imm)) ||
          !bounds(x).fitsS((u32)i->imm))
        continue;
      replace(i, x);
      pushArg(x, demP[i->id]);
    }
    wKeep = keep;
    wEpoch = irEpoch;
    propagate();
  }
  // (an address of narrowed terms is no pointer's extension any more)
  for (Inst* i : narrowList)
    if (!i->dead && demP[i->id] < W) {
      i->touched |= i->lowBits != demP[i->id];
      i->lowBits = demP[i->id];
      if (i->ptr)
        i->noOvf = false;
    }
  trimVec(narrowList);
  for (Inst* i : cands) {
    if (i->dead)
      continue;
    if ((i->op == Op::SExt || i->op == Op::ZExt) && demP[i->id] <= i->imm)
      replace(i, i->args[0]);
    // a mask that keeps every bit the users read
    else if (i->op == Op::And && demP[i->id] < W)
      for (u32 k = 0; k < 2; k++) {
        Inst* m = i->args[1 - k];
        if (isC(m) && ((u64)m->imm & lowMask(demP[i->id])) == lowMask(demP[i->id])) {
          replace(i, i->args[k]);
          break;
        }
      }
  }
  // splitPhis asks for dominating guards (extendedFrom)
  if (hasExt) {
    dominators();
    splitPhis(dem);
  }
  trimVec(cands);
}

// A loop header's phi of b-bit extended values, some of them extensions,
// whose users in the loop need only its low b bits: those keep it, the
// users after the loop get its extension at the use (for a
// phi, at the end of the edge's block). Its extended operands then need
// no extension: a narrow accumulator of a loop is extended where the
// loop is left.
void Opt::splitPhis(const Vec<u8>& dem) {
  static const u32 widths[] = {8, 16, 32};
  bool haveDom = false;
  Vec<u8>& body = scrByte;
  Vec<Block*>& work = scrBlocks;
  Vec<Inst*>& phis = scrInsts;
  phis.clear();
  for (Block* bb : f->blocks)
    for (Inst* p : bb->insts) {
      if (p->op != Op::Phi)
        break;
      if (!p->dead && p->ty == IT_W)
        phis.push(p);
    }
  // each instruction's mask once across phis until a rewrite mutates the IR
  static thread_local Vec<u32> memo, memoStamp;
  static thread_local Vec<Inst*> web;
  memo.resize(f->nextId);
  memoStamp.assign(f->nextId, 0);
  u32 curStamp = 1;
  for (Inst* p : phis) {
    if (p->dead)
      continue;
    if (f->nextId > memo.n) {
      u32 old = memo.n;
      memo.resize(f->nextId);
      memoStamp.resize(f->nextId);
      memset(memoStamp.p + old, 0, (f->nextId - old) * sizeof(u32));
    }
    // only an extension among its operands gains: counters have none
    auto extMask = [&](Inst* a, auto& self) -> u32 {
      if (memoStamp[a->id] == curStamp)
        return memo[a->id];
      u32 m = 0;
      if (a->op == Op::SExt || a->op == Op::ZExt) {
        for (u32 k = 0; k < countof(widths); k++)
          if ((u32)a->imm == widths[k])
            m = 1u << (k * 2 + (a->op == Op::ZExt ? 1u : 0u));
      } else if (a->op == Op::Select) {
        m = self(a->args[1], self) | self(a->args[2], self);
      }
      memoStamp[a->id] = curStamp;
      return memo[a->id] = m;
    };
    u32 mask = 0;
    for (Inst* a : p->args)
      mask |= extMask(a, extMask);
    if (!mask)
      continue;
    u32 b = 0;
    bool sign = false;
    for (u32 k = 0; k < countof(widths) && !b; k++) {
      u32 w = widths[k];
      if (w >= M->wordBits)
        continue;
      if ((mask & (1u << (k * 2))) && extendedFrom(p, w, true)) {
        b = w;
        sign = true;
      } else if ((mask & (1u << (k * 2 + 1))) && extendedFrom(p, w, false))
        b = w;
    }
    if (!b)
      continue;
    if (!haveDom) {
      dominators();
      haveDom = true;
    }
    // the phi heads a loop, and the users needing more are outside it
    Block* H = p->bb;
    body.resize(f->blocks.n);
    if (body.n)
      memset(body.p, 0, body.n);
    work.clear();
    for (Block* q : H->preds)
      if (order[q->id] >= 0 && dominates(H, q) && !body[q->id]) {
        body[q->id] = 1;
        work.push(q);
      }
    if (!work.n)
      continue;
    body[H->id] = 1;
    while (work.n) {
      Block* x = work.back();
      work.pop();
      for (Block* q : x->preds)
        if (!body[q->id] && order[q->id] >= 0) {
          body[q->id] = 1;
          work.push(q);
        }
    }
    // the phi and what its latches pass it (a rotated loop is left there); not
    // a constant, which its other users share (a switch's cases stay constants)
    web.clear();
    web.pushFast(p);
    for (u32 k = 0; k < H->preds.n; k++) {
      Inst* a = p->args[k];
      bool seen = false;
      for (Inst* w : web)
        seen |= w == a;
      if (!seen && !isC(a) && body[H->preds[k]->id] && body[a->bb->id] && a->ty == IT_W)
        web.push(a);
    }
    auto isWeb = [&](Inst* u) { for (Inst* w : web) if (w == u) return true; return false; };
    bool low = false, high = false, inside = false;
    for (Inst* w : web)
      for (Inst* u : w->users)
        if (u->op != Op::DbgValue)
          for (u32 k = 0; k < u->args.n; k++)
            if (u->args[k] == w) {
              u32 du = isWeb(u) ? b : (u->ty == IT_W && u->id < dem.n ? dem[u->id] : M->wordBits);
              u32 n = needs(u, k, du);
              if (n <= b) {
                low = true;
                continue;
              }
              high = true;
              inside |= body[u->bb->id];
            }
    if (!low || !high || inside)
      continue;
    // the loop's own extensions; without one the exit's gains nothing (and
    // simplify() folds it away again)
    Op extOp = sign ? Op::SExt : Op::ZExt;
    auto unwrap = [&](Inst* x, bool look, auto& self) -> bool {
      if (x->dead)
        return false;
      bool any = x->op == extOp && (u32)x->imm == b;
      if (any && !look)
        replace(x, x->args[0]);
      else if (x->op == Op::Select)
        for (u32 k = 1; k <= 2; k++)
          any |= irRealUsers(x->args[k], 2) == 1 && self(x->args[k], look, self);
      return any;
    };
    bool own = false;
    for (Inst* w : web)
      own |= unwrap(w, true, unwrap);
    if (!own)
      continue;
    // a new block invalidates the dominators: the rest waits a round
    bool split = false;
    for (Inst* w : web) {
      Vec<Inst*> us;
      for (Inst* u : w->users)
        if (!isWeb(u) && u->op != Op::DbgValue)
          us.push(u);
      for (Inst* u : us)
        for (u32 k = 0; k < u->args.n; k++) {
          if (u->args[k] != w || needs(u, k, u->ty == IT_W && u->id < dem.n ? dem[u->id] : M->wordBits) <= b)
            continue;
          Block* at = u->op == Op::Phi ? u->bb->preds[k] : u->bb;
          // on an exit edge from the loop, in a block of its own
          if (u->op == Op::Phi && at->id < body.n && body[at->id] && at->succs.n > 1) {
            at = splitEdge(u->bb, k);
            split = true;
          }
          u32 pos = u->op == Op::Phi ? at->insts.n - 1 : 0;
          while (u->op != Op::Phi && at->insts[pos] != u)
            pos++;
          Inst* e = insertAt(at, pos, sign ? Op::SExt : Op::ZExt, IT_W, u->loc);
          e->imm = b;
          addArg(e, w);
          setArg(u, k, e);
          changed = true;
        }
      if (split)
        return;
    }
    // every user of web now needs at most b bits
    for (Inst* w : web)
      unwrap(w, false, unwrap);
    if (++curStamp == 0) {
      memset(memoStamp.p, 0, memoStamp.n * sizeof(u32));
      curStamp = 1;
    }
  }
}

RIVR_NOINLINE bool Opt::signedCompares() {
  bool any = false;
  auto plain = [&](Inst* x) { return bounds(x).fits(31, false); };
  // a 32-bit rotation's expansion ends in such an extension
  auto zext = [](Inst* x) { return (x->op == Op::ZExt || x->op == Op::RotL || x->op == Op::RotR) && x->imm == 32; };
  auto fits = [&](Inst* x) { return zext(x) || plain(x) || (isC(x) && !((u64)x->imm >> 32)); };
  for (Block* bb : f->blocks)
    for (u32 k = 0; k < bb->insts.n; k++) {
      Inst* i = bb->insts[k];
      if (i->dead || i->imm || i->ptr || (i->op != Op::Eq && i->op != Op::Ne && i->op != Op::LtU && i->op != Op::LeU) ||
          i->args[0]->ty != IT_W || !fits(i->args[0]) || !fits(i->args[1]) || (!zext(i->args[0]) && !zext(i->args[1])))
        continue;
      for (u32 a = 0; a < 2; a++) {
        Inst *x = i->args[a], *s = x;
        if (isC(x) && !plain(x)) {
          s = wordBefore(i, (u64)(i64)(i32)x->imm);
        } else if (zext(x)) {
          s = x->op == Op::ZExt ? x->args[0] : x;
          if (!extendedFrom(s, 32, true)) {
            while (bb->insts[k] != i)
              k++;
            s = insertAt(bb, k++, Op::SExt, IT_W, i->loc, s);
            s->imm = 32;
          }
        }
        setArg(i, a, s);
      }
      while (bb->insts[k] != i)
        k++;
      any = true;
    }
  if (any)
    irEpoch++;
  return any;
}

// A word compare of two values extended from 32 bits compares their low
// 32 bits, so their extensions may go (32-bit instruction forms): signed
// order of sign extended values is that of i32, unsigned order that of
// u32, either for zero extended ones; last, so earlier passes see words.
// Without such compares, where registers keep 32-bit values sign extended:
// that keeps the unsigned order of zero extended ones.
bool Opt::narrowCompares() {
  if (M->wordBits != 64)
    return false;
  if (!(M->features & FT_CMP32))
    return M->abiExt == ABI_EXT_SEXT32 && signedCompares();
  bool any = false;
  for (Block* bb : f->blocks)
    for (Inst* i : bb->insts) {
      if (i->dead || !isCmp(i->op) || i->imm || i->args[0]->ty != IT_W)
        continue;
      Inst *a = i->args[0], *b = i->args[1];
      // a bit by its number is a test of the word
      auto bit = [](Inst* x) {
        x = x->op == Op::ZExt ? x->args[0] : x;
        return x->op == Op::Shl && isK(x->args[0], 1);
      };
      if (a->op == Op::And && (bit(a->args[0]) || bit(a->args[1])))
        continue;
      auto fits = [&](bool sign) {
        return extendedFrom(a, 32, sign) && extendedFrom(b, 32, sign);
      };
      bool s = fits(true), z = !s && fits(false);
      // range check (x + c) <u k or <=u k (or swapped) where x is 32-bit
      // extended and [lo, hi] fits in its 32-bit range: 32-bit compare matches
      auto range32 = [&](Inst* sum, Inst* kc, bool strict) {
        if (sum->op != Op::Add || !isC(kc) || kc->imm < (strict ? 1 : 0) || (u64)kc->imm > 0xffffffffull)
          return false;
        Inst* x = isC(sum->args[1]) ? sum->args[0] : isC(sum->args[0]) ? sum->args[1]
                                                                       : nullptr;
        if (!x)
          return false;
        i64 c = (x == sum->args[0] ? sum->args[1] : sum->args[0])->imm;
        u64 span = (u64)(strict ? kc->imm - 1 : kc->imm);
        if (extendedFrom(x, 32, true) && c >= -0x7fffffffll && c <= 0x80000000ll && -c + (i64)span <= 0x7fffffffll)
          return true;
        u64 lo = 0ull - (u64)c;
        return extendedFrom(x, 32, false) && lo <= 0xffffffffull && lo + span <= 0xffffffffull;
      };
      if (!s && !z &&
          !((i->op == Op::LeU || i->op == Op::LtU) &&
            (range32(a, b, i->op == Op::LtU) || range32(b, a, i->op == Op::LeU))))
        continue;
      if (z && i->op == Op::LtS)
        i->op = Op::LtU;
      else if (z && i->op == Op::LeS)
        i->op = Op::LeU;
      i->imm = 32;
      i->touched = any = true;
    }
  if (any)
    irEpoch++;
  return any;
}

// Likewise a division of such values by a variable (FT_DIV32: 32-bit
// divide instructions, faster than the 64-bit ones; constant divisors
// multiply): signed of sign extended values, unsigned of zero extended ones
bool Opt::narrowDivisions() {
  if (M->wordBits != 64 || (M->features & (FT_DIV | FT_DIV32)) != (FT_DIV | FT_DIV32))
    return false;
  bool any = false;
  for (Block* bb : f->blocks)
    for (Inst* i : bb->insts) {
      if (i->dead || i->imm || i->ty != IT_W || i->op < Op::DivS || i->op > Op::RemU || isC(i->args[1]))
        continue;
      Inst *a = i->args[0], *b = i->args[1];
      bool s = i->op == Op::DivS || i->op == Op::RemS;
      // signed division of zero extended values is unsigned
      if (s) {
        if (extendedFrom(a, 32, false) && extendedFrom(b, 32, false)) {
          i->op = i->op == Op::DivS ? Op::DivU : Op::RemU;
        } else if (extendedFrom(a, 32, true) && extendedFrom(b, 32, true)) {
          // 32-bit signed divide traps/wraps on INT32_MIN / -1, defined in 64-bit
          bool safeA = (isC(a) && a->imm != INT32_MIN) || extendedFrom(a, 31, true) || extendedFrom(a, 32, false);
          bool safeB = (isC(b) && b->imm != -1) || extendedFrom(b, 32, false);
          if (!i->noOvf && !safeA && !safeB)
            continue;
        } else {
          continue;
        }
      } else if (!(extendedFrom(a, 32, false) && extendedFrom(b, 32, false))) {
        continue;
      }
      i->imm = 32;
      i->touched = any = true;
    }
  if (any)
    irEpoch++;
  return any;
}

// A quotient and the remainder of the same two words (legalization's helper
// calls), one dominating the other: one call of the helper that returns both,
// the remainder through memory (libgcc's __udivmoddi4, __divmoddi4)
bool Opt::pairDivisions() {
  if (M->wordBits != 32 || (M->features & FT_MULDIV64))
    return false;
  static const char* const names[] = {"__udivdi3", "__umoddi3", "__divdi3", "__moddi3"};
  ::Sym syms[countof(names)];
  for (u32 k = 0; k < countof(names); k++)
    syms[k] = strtab.intern(names[k]);
  auto kind = [&](Inst* c) {
    u32 k = countof(names);
    if (!c->dead && c->op == Op::Call)
      for (k = 0; k < countof(names) && M->funcs[(u32)c->imm]->name != syms[k];)
        k++;
    return k;
  };
  auto second = [&](Inst* c) {
    for (Inst* u : c->users)
      if (!u->dead && u->op == Op::CallRes)
        return u;
    return (Inst*)nullptr;
  };
  u32 slot = ~0u;
  bool any = false;
  Vec<Inst*> peers;
  if (f->blocks.n > 1)
    ensureDomKids();
  for (Block* b : f->blocks)
    for (u32 at = 0; at < b->insts.n; at++) {
      Inst* i = b->insts[at];
      u32 k = kind(i);
      Inst* key = nullptr;
      for (u32 j = 0; k < countof(names) && j < i->args.n && !key; j++)
        key = isC(i->args[j]) ? nullptr : i->args[j];
      if (!key)
        continue;
      peers.clear();
      for (Inst* u : key->users) {
        bool same = u != i && kind(u) == (k ^ 1) && u->args.n == i->args.n;
        for (u32 j = 0; same && j < i->args.n; j++)
          same = u->args[j] == i->args[j];
        for (u32 j = 0; same && j < peers.n; j++)
          same = peers[j] != u;
        if (same && (u->bb == b ? indexOf(b, u) > at : dominates(b, u->bb)))
          peers.push(u);
      }
      if (!peers.n)
        continue;
      if (slot == ~0u) {
        slot = f->slots.n;
        f->slots.push(Slot{8, 8});
      }
      Inst* sl = insertAt(b, at++, Op::Slot, IT_W, i->loc);
      sl->imm = slot;
      Inst* hi = second(i);
      if (!hi) {
        hi = insertAt(b, at + 1, Op::CallRes, IT_W, i->loc, i);
        hi->imm = 1;
      } else if (at + 1 >= b->insts.n || b->insts[at + 1] != hi) {
        // users of i between the two would read the slot before its loads
        hi->bb->insts.erase(indexOf(hi->bb, hi));
        b->insts.insert(at + 1, hi);
        hi->bb = b;
      }
      Inst* four = entryConst(f, i, 4, IT_W);
      u32 p = indexOf(b, hi);
      Inst* up = insertAt(b, p + 1, Op::Add, IT_W, i->loc, sl, four);
      Inst* r0 = insertAt(b, p + 2, Op::Load, IT_W, i->loc, sl);
      Inst* r1 = insertAt(b, p + 3, Op::Load, IT_W, i->loc, up);
      r0->size = r1->size = 4;
      Inst *rlo = M->bigEndian ? r1 : r0, *rhi = M->bigEndian ? r0 : r1;
      // i returns the quotient: its remainder's users read the slot
      if (k & 1) {
        replaceAllUses(i, rlo);
        replaceAllUses(hi, rhi);
        setArg(hi, 0, i);
        i->lowBits = i->zeroAbove = i->signBits = hi->lowBits = hi->zeroAbove = hi->signBits = 0;
      }
      for (Inst* u : peers) {
        Inst* uh = second(u);
        if (uh)
          replace(uh, k & 1 ? hi : rhi);
        replace(u, k & 1 ? i : rlo);
      }
      i->imm = helperFunc(*M, k < 2 ? "__udivmoddi4" : "__divmoddi4");
      addArg(i, sl);
      i->aux = 1;
      any = true;
    }
  if (any)
    irEpoch++;
  return any;
}

bool Opt::calls(Block* b) {
  if (b->called)
    return true;
  for (Inst* i : b->insts)
    if (!i->dead && isMemBarrier(i->op))
      return true;
  return false;
}

bool Opt::stores(Block* b) {
  for (Inst* i : b->insts)
    if (!i->dead && (i->op == Op::Store || i->op == Op::VStore || isMemWrite(i->op)))
      return true;
  return false;
}

bool Opt::returns(Block* b) {
  Inst* t = b->term();
  return t && t->op == Op::Ret && t->imm != RET_NEVER;
}

bool Opt::throws(Block* b) {
  Inst* t = b->term();
  return t && t->op == Op::Ret && t->imm == RET_NEVER;
}

// the block a jump of only b passes control to, else null
Block* Opt::jumpsTo(Block* b) {
  Inst* t = b->term();
  return t && t->op == Op::Br ? t->tgt[0] : nullptr;
}

// b past blocks of only a jump
Block* Opt::through(Block* b) {
  for (u32 k = 0; k < f->blocks.n; k++) {
    Block* t = jumpsTo(b);
    bool only = t != nullptr && t != b;
    for (Inst* i : b->insts)
      only &= i->op == Op::Br || i->op == Op::DbgValue;
    if (!only)
      break;
    b = t;
  }
  return b;
}

void Opt::postDominators() {
  u32 nb = f->blocks.n;
  Vec<u32> exits;
  for (Block* b : f->blocks)
    if (order[b->id] >= 0 && !b->succs.n)
      exits.push(b->id);
  Block** bp = f->blocks.p;
  auto next = [&](u32 v, u32 k) {
    if (v == nb)
      return k < exits.n ? exits[k] : GRAPH_END;
    if (k >= bp[v]->preds.n)
      return GRAPH_END;
    u32 p = bp[v]->preds.p[k]->id;
    return order[p] >= 0 ? p : GRAPH_SKIP;
  };
  graphDominators(nb + 1, nb, next, [](u32) { return false; }, ipdom);
  domScratch.trim();
  graphIntervals(ipdom, nb, pdomIn, pdomOut);
}

// Ball and Larus' heuristics, each with the probability of the successor it predicts
// (BH_PTR's and BH_NEG's measured). Integers against zero or a constant and stores are right
// or wrong by program: without evidence (one half), as the candidates after them, all
// computed only for --branch-stats, whose output tests/bench/branchfit.cc fits rates to
enum : u8 { BH_PTR,
            BH_CALL,
            BH_NEG,
            BH_FEQ,
            BH_EXIT,
            BH_RET,
            BH_HEAD,
            BH_GUARD,
            BH_RECORD,
            BH_ZERO,
            BH_CONST,
            BH_STORE,
            BH_FIELD,
            BH_ELEM,
            BH_FLAG,
            BH_CHAIN,
            BH_SKIP,
            BH_N };
static const char* const bhName[BH_N] = {"ptr", "call", "neg", "feq", "exit", "ret", "head", "guard", "record", "zero", "const", "store", "field", "elem", "flag", "chain", "skip"};
static const double bhRate[BH_N] = {0.77, 0.78, 0.55, 0.84, 0.80, 0.72, 0.75, 0.62, 0.95, 0.50, 0.50, 0.50, 0.50, 0.50, 0.50, 0.50, 0.50};
static const double LBH = 0.88;

// per heuristic 1 where it predicts b's first successor, -1 the second, 0
// where it does not apply; false for a branch decided otherwise (*q)
bool Opt::branchEvidence(Block* b, i8* dir, double* q) {
  Inst* t = b->term();
  for (u32 h = 0; h < BH_N; h++)
    dir[h] = 0;
  Block *s = through(b->succs[0]), *o = through(b->succs[1]);
  bool st = throws(s), ot = throws(o);
  if (st != ot) {
    *q = st ? 1.0 / (1 << 20) : 1 - 1.0 / (1 << 20);
    return false;
  }
  bool sb = dominates(s, b), ob = dominates(o, b);
  if (sb || ob) {
    *q = sb == ob ? 0.5 : sb ? LBH
                             : 1 - LBH;
    return false;
  }
  // a property of exactly one successor predicts it taken or not
  auto one = [&](u32 h, bool hs, bool ho, bool taken) {
    if (hs != ho)
      dir[h] = hs == taken ? 1 : -1;
  };
  // the condition predicted to hold
  bool sTrue = b->succs[0] == t->tgt[0];
  auto holds = [&](u32 h, bool c) { dir[h] = c == sTrue ? 1 : -1; };
  Inst* c = t->op == Op::CondBr ? t->args[0] : nullptr;
  if (c && (c->op == Op::Eq || c->op == Op::Ne) && c->ptr)
    holds(BH_PTR, c->op == Op::Ne);
  // A call reached unconditionally on one arm may also have other predecessors.
  auto call = [&](Block* x) {
    Block* y = jumpsTo(x);
    return (calls(x) && !postdominates(x, b)) || (y && calls(y) && !postdominates(y, b));
  };
  one(BH_CALL, call(s), call(o), false);
  // integers equal to zero or a constant, less than or equal to zero; floats equal
  if (c && !c->ptr && (c->op == Op::Eq || c->op == Op::Ne || c->op == Op::LtS || c->op == Op::LeS)) {
    Inst *x = c->args[0], *y = c->args[1];
    bool kx = isC(x) && !isFloatTy(x->ty), ky = isC(y) && !isFloatTy(y->ty);
    bool zx = kx && !x->imm, zy = ky && !y->imm;
    if (c->op == Op::Eq || c->op == Op::Ne) {
      if (M->branchStats && (kx || ky))
        holds(zx || zy ? BH_ZERO : BH_CONST, c->op == Op::Ne);
    } else if (zy || zx)
      holds(BH_NEG, zx);
  } else if (c && (c->op == Op::FEq || c->op == Op::FNe))
    holds(BH_FEQ, c->op == Op::FNe);
  i32 l = innermost[b->id];
  bool sh = loopOfHead[s->id] >= 0, oh = loopOfHead[o->id] >= 0;
  if (l >= 0 && !sh && !oh)
    one(BH_EXIT, inLoop(l, s), inLoop(l, o), true);
  auto ret = [&](Block* x) {
    Block* y = jumpsTo(x);
    return returns(x) || (y && returns(y));
  };
  one(BH_RET, ret(s), ret(o), false);
  auto store = [&](Block* x) { return M->branchStats && stores(x) && !postdominates(x, b); };
  one(BH_STORE, store(s), store(o), false);
  // loop headers and preheaders
  auto head = [&](Block* x) {
    Block* y = jumpsTo(x);
    return (loopOfHead[x->id] >= 0 || (y && loopOfHead[y->id] >= 0 && dominates(x, y))) && !postdominates(x, b);
  };
  one(BH_HEAD, head(s), head(o), true);
  // the compared values used in a successor (guarded uses)
  if (c) {
    auto guard = [&](Block* x) {
      if (postdominates(x, b))
        return false;
      auto use = [&](Inst* u) { return u->op != Op::Phi && u->op != Op::DbgValue && !isCmp(u->op) && !isFCmp(u->op); };
      // by v's users or x's instructions, the fewer (a switch's value has thousands)
      auto used = [&](Inst* v) {
        if (isC(v))
          return false;
        if (v->users.n > x->insts.n) {
          for (Inst* u : x->insts)
            if (use(u))
              for (Inst* a : u->args)
                if (a == v)
                  return true;
          return false;
        }
        for (Inst* u : v->users)
          if (u->bb == x && use(u))
            return true;
        return false;
      };
      if (!isCmp(c->op) && !isFCmp(c->op))
        return used(c);
      for (Inst* a : c->args)
        if (used(a))
          return true;
      return false;
    };
    one(BH_GUARD, guard(s), guard(o), true);
  }
  if (i32 r = c && l >= 0 ? record(b, c, l) : 0)
    dir[BH_RECORD] = r > 0 ? -1 : 1;
  if (M->branchStats)
    candidates(b, dir);
  return true;
}

// A loop's running minimum or maximum: 1 where b's first successor replaces it by the value
// compared with it, -1 the second. The i-th of values in random order does with probability 1 / i
i32 Opt::record(Block* b, Inst* c, i32 l) {
  if (c->args.n != 2 || c->op == Op::Eq || c->op == Op::Ne || c->op == Op::FEq || c->op == Op::FNe)
    return 0;
  // of all values, not those a test before let through
  for (Block* p : f->blocks[loopBlocks[(u32)l][0]]->preds)
    if (inLoop(l, p) && !dominates(b, p))
      return 0;
  for (u32 k = 0; k < 2; k++) {
    Inst *n = c->args[k], *old = c->args[1 - k];
    if (n->op == Op::Phi || !n->bb || !inLoop(l, n->bb) || old->op != Op::Phi || !inLoop(l, old->bb))
      continue;
    for (Inst* u : n->users) {
      if (u->op != Op::Phi || !inLoop(l, u->bb))
        continue;
      // the phi's operands on the ways through each successor
      bool isNew[2] = {}, isOld[2] = {};
      for (u32 j = 0; j < u->args.n; j++) {
        Block* p = u->bb->preds[j];
        for (u32 s = 0; s < 2; s++)
          if (p == b ? b->succs[s] == u->bb : b->succs[s] != u->bb && dominates(b->succs[s], p)) {
            isNew[s] |= u->args[j] == n;
            isOld[s] |= u->args[j] == old;
          }
      }
      for (u32 s = 0; s < 2; s++)
        if (isNew[s] && !isOld[s] && isOld[1 - s] && !isNew[1 - s])
          return s ? -1 : 1;
    }
  }
  return 0;
}

// --branch-stats: evidence without a rate so far, for tests/bench/branchfit.cc to judge
void Opt::candidates(Block* b, i8* dir) {
  Inst* t = b->term();
  Block *s = through(b->succs[0]), *o = through(b->succs[1]);
  bool sTrue = b->succs[0] == t->tgt[0];
  auto holds = [&](u32 h, bool c) { dir[h] = c == sTrue ? 1 : -1; };
  auto strip = [](Inst* v) {
    while (v->op == Op::SExt || v->op == Op::ZExt || (v->op == Op::And && isC(v->args[1])))
      v = v->args[0];
    return v;
  };
  Inst* c = t->op == Op::CondBr ? t->args[0] : nullptr;
  if (c && isCmp(c->op) && !c->ptr) {
    Inst *x = strip(c->args[0]), *y = strip(c->args[1]);
    bool eq = c->op == Op::Eq || c->op == Op::Ne;
    Inst* v = isC(y) ? x : isC(x) ? y
                                  : nullptr;
    // against a constant: a value loaded at a fixed offset of its base (a field) or
    // at a varying address (an element)
    if (eq && v && v->op == Op::Load) {
      Inst* a = v->args[0];
      while (a->op == Op::Add && isC(a->args[1]))
        a = a->args[0];
      holds(a->op == Op::Add || a->op == Op::Phi ? BH_ELEM : BH_FIELD, c->op == Op::Ne);
    }
    // the unequal successor compares the same value again (a chain of cases)
    Block* ne = (c->op == Op::Ne) == sTrue ? s : o;
    Inst* nt = ne->term();
    Inst* nc = eq && v && nt && nt->op == Op::CondBr ? nt->args[0] : nullptr;
    if (nc && (nc->op == Op::Eq || nc->op == Op::Ne) && (strip(nc->args[0]) == v || strip(nc->args[1]) == v))
      holds(BH_CHAIN, c->op == Op::Ne);
  } else if (c && !isCmp(c->op) && !isFCmp(c->op))
    holds(BH_FLAG, true);
  // the successor that is the join: the conditional code is skipped
  bool ps = postdominates(s, b), po = postdominates(o, b);
  if (ps != po)
    dir[BH_SKIP] = ps ? 1 : -1;
}

double Opt::branchProb(Block* b) {
  Inst* t = b->term();
  if (t->op == Op::CondBr && isC(t->args[0]))  // decided, by the unswitcher
    return (t->args[0]->imm != 0) == (b->succs[0] == t->tgt[0]);
  if (b->succs.n == 2 && b->succs[0]->rare != b->succs[1]->rare)
    return b->succs[0]->rare ? 0.002 : 0.998;
  if (t->aux) {
    double q = (t->aux - 1) / 1000.0;
    return b->succs[0] == t->tgt[0] ? q : 1 - q;
  }
  i8 dir[BH_N];
  double p = 0.5;
  if (!branchEvidence(b, dir, &p))
    return p;
  // all evidence combined (Dempster-Shafer for two outcomes)
  for (u32 h = 0; h < BH_N; h++)
    if (dir[h]) {
      double q = dir[h] > 0 ? bhRate[h] : 1 - bhRate[h];
      p = p * q / (p * q + (1 - p) * (1 - q));
    }
  return p;
}

void Opt::branchProbs() {
  prob.resize(f->blocks.n);
  for (Block* b : rpo) {
    Vec<double>& p = prob[b->id];
    p.clear();
    Inst* t = b->term();
    u32 n = b->succs.n;
    if (t && (t->op == Op::CondBr || t->op == Op::CountBr) && n == 2 && b->succs[0] != b->succs[1]) {
      double q = branchProb(b);
      p.push(q);
      p.push(1 - q);
    } else
      for (u32 k = 0; k < n; k++)
        p.push(1.0 / n);
  }
}

// operands of x that stay live down to block t only for x
u32 Opt::keptLive(const Inst* x, Block* t) {
  u32 kept = 0;
  for (u32 k = 0; k < x->args.n; k++) {
    Inst* a = x->args[k];
    bool live = leaf(a) || (k && a == x->args[0]);
    u32 others = 0;
    for (u32 n = 0; n < a->users.n && !live; n++) {
      Inst* u = a->users[n];
      if (u != x && u->op != Op::DbgValue)
        live = ++others > PLACE_USERS || dominates(t, u->bb);
    }
    kept += !live;
  }
  return kept;
}

// A pure value, or a load nothing on the way may overwrite, moves to the
// latest block dominating its uses, of those up to its own the one run least
// often and in no loop its block is outside of (Click, "Global code motion /
// global value numbering", PLDI 1995, scheduled late; Knoop, Ruething and
// Steffen, "Partial dead code elimination", PLDI 1994, without copies); a
// phi uses its operand at the end of the predecessor. Two operands kept
// live for it only move out of a loop. Debug markers of it that the new
// place does not dominate are dropped.
void Opt::placeLate() {
  u32 nb = f->blocks.n;
  if (nb <= 1)
    return;
  dominators();
  // a cycle entered past its head hides how often its blocks run
  for (Block* p : rpo)
    for (Block* s : p->succs)
      if (order[s->id] <= order[p->id] && !dominates(s, p))
        return;
  // the common case, a use under the block found so far, takes no walk
  auto lca = [&](Block* a, Block* b) {
    if (dominates(a, b))
      return a;
    while (a != b) {
      while (order[a->id] > order[b->id])
        a = f->blocks[(u32)idom[a->id]];
      while (order[b->id] > order[a->id])
        b = f->blocks[(u32)idom[b->id]];
    }
    return a;
  };
  Vec<double> freq;
  Vec<u32>& seen = scrU32;
  Vec<Block*>& work = scrBlocks;
  u32 gen = 0, walk = PLACE_WALK * nb;
  bool mem = false, loads = false;
  // nothing from x in b to the start of t may overwrite what x loads
  auto unwritten = [&](Inst* x, u32 j, Block* b, Block* t) {
    Inst* obj = addrObj(x->args[0]);
    for (u32 k = j + 1; k < b->insts.n; k++)
      if (overwrites(b->insts[k], x, obj, false))
        return false;
    work.clear();
    gen++;
    auto from = [&](Block* y) {
      for (Block* p : y->preds)
        if (p != b && seen[p->id] != gen) {
          seen[p->id] = gen;
          work.push(p);
        }
    };
    from(t);
    for (u32 k = 0; k < work.n; k++) {
      Block* y = work[k];
      if (!walk || y->isEhPad)
        return false;
      walk--;
      if (blkMem[y->id].flags & (BM_STORE | BM_CALL | BM_VOL | BM_SLOTEND))
        for (Inst* i : y->insts)
          if (overwrites(i, x, obj, false))
            return false;
      from(y);
    }
    return true;
  };
  for (u32 r = rpo.n; r-- > 0;) {
    Block* b = rpo[r];
    for (u32 j = b->insts.n; j-- > 0;) {
      Inst* x = b->insts[j];
      Op o = x->op;
      bool load = o == Op::Load && !x->vol && x->size;
      if (isVecTy(x->ty) || (!load && (!numberable(x) || !x->args.n || (o >= Op::DivS && o <= Op::RemU))))
        continue;
      // after the expansion a byte swap is one with its load where only loads and stores swap
      if (expanded && o == Op::Bswap && !(M->features & FT_BSWAP))
        continue;
      Block* l = nullptr;
      for (Inst* u : x->users) {
        if (u->op == Op::DbgValue)
          continue;
        Block* ub = u->bb;
        if (u->op == Op::Phi)
          for (u32 k = 0; k < u->args.n; k++)
            if (u->args[k] == x) {
              ub = u->bb->preds[k];
              l = l ? lca(l, ub) : ub;
            }
        if (u->op != Op::Phi)
          l = l ? lca(l, ub) : ub;
      }
      if (!l || l == b || !dominates(b, l))
        continue;
      if (!freq.n)
        frequencies(freq);
      Block* t = nullptr;
      double least = freq[b->id] * PLACE_GAIN;
      i32 loop = innermost[b->id];
      for (Block* c = l; c != b; c = f->blocks[(u32)idom[c->id]]) {
        if (freq[c->id] >= least || c->isEhPad || (innermost[c->id] >= 0 && !inLoop(innermost[c->id], b)))
          continue;
        // a latch of only a jump stays one: the branch to it is the loop's
        bool jump = c->succs.n == 1 && dominates(c->succs[0], c);
        for (u32 k = 0; k < c->insts.n && jump; k++)
          jump = c->insts[k]->op == Op::Phi || c->insts[k]->op == Op::DbgValue || c->insts[k]->op == Op::Br;
        if (!jump) {
          least = freq[c->id];
          t = c;
        }
      }
      if (!t)
        continue;
      if (keptLive(x, t) > 1 && (loop < 0 || inLoop(loop, t)))
        continue;
      if (load) {
        if (!mem) {
          ensureBlkMem();
          slotEscapeAnalysis();
          seen.assign(nb, 0);
          mem = true;
        }
        if (!unwritten(x, j, b, t))
          continue;
        loads = true;
      }
      Vec<Inst*> dbg;
      for (Inst* u : x->users)
        if (u->op == Op::DbgValue && !dominates(t, u->bb))
          dbg.push(u);
      for (Inst* u : dbg)
        dropArgs(u);
      b->insts.erase(j);
      u32 at = 0;
      while (at < t->insts.n && t->insts[at]->op == Op::Phi)
        at++;
      t->insts.insert(at, x);
      x->bb = t;
      changed = true;
    }
  }
  if (loads)
    memEpoch++;
}

// by block id: the number of natural loops the block is in (after dominators())
void Opt::loopDepth(Vec<u32>& depth) {
  u32 nb = f->blocks.n;
  depth.assign(nb, 0);
  if (!hasLoops())
    return;
  loopForest();
  // a header whose only back edge is its own makes no level
  for (Block* h : rpo) {
    i32 l = loopOfHead[h->id];
    if (l < 0)
      continue;
    bool back = false;
    for (Block* p : h->preds)
      back |= p != h && order[p->id] >= 0 && dominates(h, p);
    if (back)
      for (u32 k : loopBlocks[(u32)l])
        depth[k]++;
  }
}

// A compare only branches and selects use, some in other blocks, is
// computed again right before each block's tests, so the backends branch and select on
// the compare itself; a loop's
// test of a value from outside it stays a test of a register. A branch on
// a constant compared with a value tests the value: c < x as !(x <= c).
void Opt::sinkCompares() {
  bool sel = M->features & FT_SELECT;
  if (f->blocks.n > 1) {
    bool haveDepth = false;
    Vec<u32> depth;
    auto test = [&](Inst* u, Inst* c) {
      return u->op == Op::CondBr || (sel && u->op == Op::Select && u->args[0] == c && u->args[1] != c && u->args[2] != c);
    };
    Vec<Inst*> cmps, tests;
    for (Block* b : f->blocks)
      for (Inst* i : b->insts)
        if (!i->dead && (isCmp(i->op) || isFCmp(i->op)) && !isVecTy(i->ty))
          cmps.push(i);
    for (Inst* c : cmps) {
      bool cross = false;
      for (Inst* u : c->users)
        if (u->op != Op::DbgValue && u->bb != c->bb) {
          cross = true;
          break;
        }
      if (!cross)
        continue;
      if (!haveDepth) {
        dominators();
        loopDepth(depth);
        haveDepth = true;
      }
      // a 0/1 value that stays: its register tests are no longer than compares
      bool value = false;
      for (Inst* u : c->users)
        value |= u->op != Op::DbgValue && (!test(u, c) || depth[u->bb->id] > depth[c->bb->id]);
      while (!value) {
        tests.clear();
        for (Inst* u : c->users)
          if (u->op != Op::DbgValue && u->bb != c->bb)
            tests.push(u);
        if (!tests.n)
          break;
        // a copy for the first one's block, before its first test there
        Block* b = tests[0]->bb;
        u32 at = b->insts.n;
        for (Inst* u : tests)
          if (u->bb == b) {
            u32 p = indexOf(b, u);
            if (p < at)
              at = p;
          }
        Inst* d = insertAt(b, at, c->op, c->ty, c->loc);
        d->imm = c->imm;
        d->size = c->size;
        d->sign = c->sign;
        d->ptr = c->ptr;
        for (Inst* a : c->args)
          addArg(d, a);
        for (Inst* u : tests)
          if (u->bb == b)
            setArg(u, 0, d);
      }
    }
  }
  for (Block* b : f->blocks)
    for (Inst* c : b->insts) {
      if (c->dead || !isCmp(c->op) || !isC(c->args[0]) || isC(c->args[1]))
        continue;
      bool only = true;
      for (Inst* u : c->users)
        only &= u->op == Op::DbgValue || u->op == Op::CondBr;
      if (only && (c->op == Op::Eq || c->op == Op::Ne))
        std::swap(c->args[0], c->args[1]);
      if (!only || c->op == Op::Eq || c->op == Op::Ne || !invert(c))
        continue;
      // its debug markers say the variable is unavailable
      for (u32 k = c->users.n; k-- > 0;) {
        Inst* u = c->users[k];
        if (u->op == Op::DbgValue)
          dropArgs(u);
      }
      for (Inst* u : c->users)
        if (u->op == Op::CondBr) {
          std::swap(u->tgt[0], u->tgt[1]);
          u->aux = u->aux ? 1002 - u->aux : 0;
        }
    }
  sinkSums();
}

// A pure Add/Sub goes down into the single-predecessor successors of branches as long as they dominate all its
// uses, avoiding dead work on sibling branches and enabling flag fusion (sub/add; jz/jnz),
// unless two operands would stay live only for it
RIVR_NOINLINE void Opt::sinkSums() {
  auto sums = [](const Inst* i) { return !i->dead && (i->op == Op::Add || i->op == Op::Sub) && i->ty == IT_W && !i->vol && i->users.n; };
  auto below = [](const Block* b, const Block* p) { return p->succs.n >= 2 && b != p && b->preds.n == 1 && b->preds[0] == p; };
  bool any = false;
  for (u32 k = 0; k < f->blocks.n && !any; k++) {
    const Block* B = f->blocks[k];
    if (B->succs.n >= 2)
      for (const Inst* i : B->insts)
        if (sums(i))
          for (const Inst* u : i->users)
            any |= !u->dead && u->op != Op::DbgValue && u->op != Op::Phi && below(u->bb, B);
  }
  if (!any)
    return;
  dominators();
  // by instruction: the block it came from and the next one that moved to the same block; by block: the first
  Vec<Block*> from;
  Vec<Inst*> next, first;
  from.resize(f->nextId);
  next.resize(f->nextId);
  first.resize(order.n);
  // The uses of an instruction are in their last place when it is its turn
  for (u32 r = rpo.n; r-- > 0;) {
    Block* B = rpo[r];
    if (B->succs.n < 2)
      continue;
    for (u32 k = B->insts.n; k-- > 0;) {
      Inst* i = B->insts[k];
      if (!sums(i))
        continue;
      Block* to = nullptr;
      for (Inst* u : i->users)
        if (!u->dead && u->op != Op::DbgValue && u->op != Op::Phi && u->bb != B) {
          const Block* o = from[u->id] ? from[u->id] : u->bb;
          if ((o == B || below(o, B)) && (!to || order[u->bb->id] < order[to->id]))
            to = u->bb;
        }
      if (!to)
        continue;
      auto reach = [&](Block* use) {
        while (to != B && !dominates(to, use))
          to = to->preds[0];
      };
      for (Inst* u : i->users)
        if (!u->dead && u->op != Op::DbgValue) {
          if (u->op != Op::Phi)
            reach(u->bb);
          else
            for (u32 e = 0; e < u->args.n; e++)
              if (u->args[e] == i)
                reach(u->bb->preds[e]);
        }
      if (to == B || keptLive(i, to) > 1)
        continue;
      for (u32 m = i->users.n; m-- > 0;) {
        Inst* d = i->users[m];
        if (d->op == Op::DbgValue && !dominates(to, d->bb))
          dropArgs(d);
      }
      from[i->id] = B;
      next[i->id] = first[to->id];
      first[to->id] = i;
      i->bb = to;
      irEpoch++;
    }
  }
  Vec<Inst*> own;
  for (Block* B : f->blocks) {
    // own instructions come after the phis and those that moved here, which are not in the list yet
    own.clear();
    for (Inst* i : B->insts)
      if (i->bb == B)
        own.push(i);
    if (own.n == B->insts.n && !first[B->id])
      continue;
    B->insts.clear();
    u32 k = 0;
    for (; k < own.n && own[k]->op == Op::Phi; k++)
      B->insts.push(own[k]);
    for (Inst* i = first[B->id]; i; i = next[i->id])
      B->insts.push(i);
    for (; k < own.n; k++)
      B->insts.push(own[k]);
  }
}

// every natural loop gets a preheader: one block
// that enters it from outside, for the code moved out of it after selection
void Opt::preheaders() {
  if (f->blocks.n <= 1 && (!f->blocks.n || !f->blocks[0]->preds.n))
    return;
  if (!hasLoops())
    return;
  Vec<Block*>& latches = scrBlocks;
  Vec<Block*>& outside = scrBlocks2;
  for (Block* H : loopHeaders()) {
    splitPreds(H, latches, outside);
    if (latches.n && outside.n && (outside.n > 1 || outside[0]->succs.n > 1))
      funnel(H, outside);
  }
}

// the natural loops (after dominators()), one per header with all its back
// edges: their blocks (the header first), enclosing loops, each block's innermost
void Opt::loopForest() {
  u32 nb = f->blocks.n;
  innermost.assign(nb, -1);
  u32 nLoops = 0;
  for (Vec<u32>& v : loopBlocks)
    v.clear();
  loopOfHead.assign(nb, -1);
  Vec<u32>& lmark = loopMark;
  lmark.assign(nb, 0);
  u32 lgen = 0;
  Vec<Block*> loopHeads, latches, work;
  Vec<i32> latchHead, latchNext;
  for (Block* b : rpo)
    for (Block* h : b->succs) {
      if (!dominates(h, b))
        continue;
      i32 l = loopOfHead[h->id];
      if (l < 0) {
        l = (i32)nLoops++;
        loopOfHead[h->id] = l;
        if (nLoops > loopBlocks.n)
          loopBlocks.add();
        loopHeads.push(h);
        latchHead.push(-1);
      }
      if (b != h) {
        latchNext.push(latchHead[(u32)l]);
        latchHead[(u32)l] = (i32)latches.n;
        latches.push(b);
      }
    }
  for (u32 l = 0; l < nLoops; l++) {
    if (!++lgen) {
      lmark.fill(0);
      lgen = 1;
    }
    Vec<u32>& blks = loopBlocks[l];
    Block* h = loopHeads[l];
    lmark[h->id] = lgen;
    blks.push(h->id);
    work.clear();
    for (i32 li = latchHead[l]; li >= 0; li = latchNext[(u32)li]) {
      Block* b = latches[(u32)li];
      if (lmark[b->id] != lgen) {
        lmark[b->id] = lgen;
        blks.push(b->id);
        work.push(b);
      }
    }
    while (work.n) {
      Block* x = work.back();
      work.pop();
      for (Block* p : x->preds)
        if (order[p->id] >= 0 && lmark[p->id] != lgen) {
          lmark[p->id] = lgen;
          blks.push(p->id);
          work.push(p);
        }
    }
  }
  loopParent.resize(nLoops);
  if (nLoops)
    loopParent.fill(-1);
  for (u32 l = 0; l < nLoops; l++) {
    u32 sz = loopBlocks[l].n;
    for (u32 k : loopBlocks[l]) {
      if (innermost[k] < 0 || sz < loopBlocks[(u32)innermost[k]].n)
        innermost[k] = (i32)l;
      i32 c = loopOfHead[k];
      if (c >= 0 && c != (i32)l && (loopParent[(u32)c] < 0 || sz < loopBlocks[(u32)loopParent[(u32)c]].n))
        loopParent[(u32)c] = (i32)l;
    }
  }
}

// Each block's frequency per run of f (Wu and Larus, Algorithm 2): loops
// from the innermost out, a header's frequency its entries' divided by one
// less the probability that an iteration returns to it.
void Opt::frequencies(Vec<double>& freq, bool stats) {
  dominators();
  loopForest();
  postDominators();
  branchProbs();
  u32 nb = f->blocks.n;
  // cyc: by header, the probability of coming back; loops by size, inner first
  Vec<double> cyc;
  cyc.assign(nb, 0);
  Vec<u32> byOrder, loops;
  for (u32 l = 0; l < loopParent.n; l++)
    loops.push(l);
  msort(loops, [&](u32 x, u32 y) { return loopBlocks[x].n < loopBlocks[y].n || (loopBlocks[x].n == loopBlocks[y].n && x < y); });
  // by loop, the share of its estimated exits that leave it as often as it is entered
  Vec<double> leaves;
  leaves.assign(loopParent.n, 1);
  freq.assign(nb, 0);
  // b's frequency to its successors; returned: what of it leaves the loop of head
  auto flow = [&](Block* b, Block* head) {
    if (b != head && cyc[b->id] > 0)
      freq[b->id] /= 1 - cyc[b->id];
    double out = 0;
    for (u32 k = 0; k < b->succs.n; k++) {
      Block* s = b->succs[k];
      double w = freq[b->id] * edgeProb(b, k);
      for (i32 l = innermost[b->id]; l >= 0 && !inLoop(l, s); l = loopParent[(u32)l])
        w *= leaves[(u32)l];
      if (order[s->id] > order[b->id])
        freq[s->id] += w;
      else if (s == head)
        cyc[s->id] += w;
      if (head && !inLoop(loopOfHead[head->id], s))
        out += w;
    }
    return out;
  };
  const double most = 1 - 1.0 / (1 << 12);
  for (u32 l : loops) {
    Block* head = f->blocks[loopBlocks[l][0]];
    byOrder.clear();
    for (u32 k : loopBlocks[l]) {
      byOrder.push(k);
      freq[k] = 0;
    }
    msort(byOrder, [&](u32 x, u32 y) { return order[x] < order[y]; });
    freq[head->id] = 1;
    // tested: the header's branch or one that returns to it leaves the loop; away: its likeliest exit
    bool tested = false;
    double away = 0;
    for (u32 k : byOrder) {
      Block* b = f->blocks[k];
      double out = flow(b, head);
      tested |= out > 0 && b->succs.n == 2 && (b == head || through(b->succs[0]) == head || through(b->succs[1]) == head);
      away = std::max(away, out);
    }
    // a cycle no such branch tests returns at most as often as its likeliest exit lets it
    // (Frechet's bound of a union)
    double least = tested ? LBH : std::min(LBH, 1 - away);
    // a body's many exit branches compound to few iterations (an interpreter's loop: 1.2):
    // without a profile a loop returns at least as often as the loop branch heuristic says;
    // what follows it runs less then, its branches keep their probabilities
    if (!f->pgoEntry && cyc[head->id] < least) {
      leaves[l] = (1 - least) / (1 - cyc[head->id]);
      cyc[head->id] = least;
    }
    if (cyc[head->id] > most)
      cyc[head->id] = most;
  }
  freq.fill(0);
  freq[0] = 1;
  for (Block* b : rpo)
    flow(b, nullptr);
  // --branch-stats: a loop of profiled branches' weight, the share of its iterations that return, its blocks
  for (u32 l = 0; stats && f->pgoEntry && l < loopParent.n; l++) {
    Block* head = f->blocks[loopBlocks[l][0]];
    bool known = true;
    for (u32 k : loopBlocks[l]) {
      Inst* t = f->blocks[k]->term();
      known &= !t || t->op != Op::CondBr || t->aux;
    }
    if (known && freq[head->id] > 0)
      fprintf(stderr, "lp %g %g %u\n", freq[head->id] * (double)f->pgoEntry, cyc[head->id], loopBlocks[l].n);
  }
}

void Opt::layout() {
  u32 nb = f->blocks.n;
  if (nb < 3)
    return;
  struct Edge {
    double w;
    u32 from, to, seq;
  };
  struct LayoutScratch {
    Vec<double> freq;
    Vec<Edge> es;
    Vec<i32> next, head, tail, prev;
    Vec<u32> adjOff, adjData, adjCur, heap;
    Vec<u8> placed;
    Vec<Block*> out;
  };
  static thread_local LayoutScratch ls;
  Vec<double>& freq = ls.freq;
  frequencies(freq, M->branchStats);
  // --branch-stats: each profiled branch's weight, its first successor's share, its evidence
  if (M->branchStats && f->pgoEntry)
    for (Block* b : rpo) {
      Inst* t = b->term();
      if (!t || t->op != Op::CondBr || b->succs.n != 2 || b->succs[0] == b->succs[1] || !t->aux)
        continue;
      i8 dir[BH_N];
      double q;
      bool ev = branchEvidence(b, dir, &q);
      fprintf(stderr, "bh %g %g", freq[b->id] * (double)f->pgoEntry, edgeProb(b, 0));
      if (!ev)
        fprintf(stderr, " loop:%d", q > 0.5 ? 1 : q < 0.5 ? -1
                                                          : 0);
      for (u32 h = 0; ev && h < BH_N; h++)
        if (dir[h])
          fprintf(stderr, " %s:%d", bhName[h], dir[h]);
      fprintf(stderr, "\n");
    }
  // the branches' probabilities of tgt[0], in permille plus one (aux),
  // for targets' hints
  for (Block* b : rpo) {
    Inst* t = b->term();
    if (!t || (t->op != Op::CondBr && t->op != Op::CountBr) || b->succs.n != 2)
      continue;
    u32 k0 = b->succs[0] == t->tgt[0] ? 0 : 1;
    t->aux = 1 + (u32)(edgeProb(b, k0) * 1000 + 0.5);
  }
  // each edge's frequency, also for the machine code's placement (IRFunc::blockWeights)
  f->blockWeights.clear();
  f->edgeWeights.clear();
  Vec<Edge>& es = ls.es;
  es.clear();
  for (Block* b : rpo) {
    u32 off = f->edgeWeights.n;
    for (u32 k = 0; k < b->succs.n; k++) {
      Block* s = b->succs[k];
      double w = freq[b->id] * edgeProb(b, k);
      f->edgeWeights.pushFast(w);
      // a back edge stays a branch: as a fallthrough it would put the
      // latch above its loop's head, and the exit edge would need a jump
      if (s == b || !s->id || dominates(s, b))
        continue;
      es.pushFast(Edge{w, b->id, s->id, es.n});
    }
    if (b->succs.n)
      f->blockWeights.pushFast(BlockWeight{b, off, b->succs.n});
  }
  msort(es, [](const Edge& x, const Edge& y) { return x.w > y.w || (x.w == y.w && x.seq < y.seq); });
  // chains as linked blocks: next, the chain's head and tail
  Vec<i32>&next = ls.next, &head = ls.head, &tail = ls.tail;
  next.assign(nb, -1);
  head.resize(nb);
  tail.resize(nb);
  for (u32 k = 0; k < nb; k++)
    head[k] = tail[k] = (i32)k;
  auto join = [&]() {
    for (const Edge& e : es) {
      u32 hu = (u32)head[e.from], hv = (u32)head[e.to];
      if (hu == hv || (u32)tail[hu] != e.from || hv != e.to)
        continue;
      next[e.from] = (i32)e.to;
      tail[hu] = tail[hv];
      for (i32 x = (i32)e.to; x >= 0; x = next[(u32)x])
        head[(u32)x] = (i32)hu;
    }
  };
  join();
  // a loop's run in a chain, from a header that tests for the exit to a
  // latch branching back to it, is rotated, the header last
  // (Pettis and Hansen, PLDI 1990, order the chains): the latch falls into the header, the exit may fall out
  // of it; the block before enters by a jump
  bool rotated = false;
  Vec<i32>& prev = ls.prev;
  prev.assign(nb, -1);
  for (u32 k = 0; k < nb; k++)
    if (next[k] >= 0)
      prev[(u32)next[k]] = (i32)k;
  for (u32 h = 1; h < nb; h++) {
    i32 l = loopOfHead[h];
    if (l < 0 || next[h] < 0)
      continue;
    Block* H = f->blocks[h];
    bool exits = false;
    for (Block* s2 : H->succs)
      exits |= !inLoop(l, s2);
    if (!exits)
      continue;
    // the loop's run after H, its last block a latch
    i32 t = -1;
    for (i32 x = next[h]; x >= 0 && inLoop(l, (u32)x); x = next[(u32)x])
      for (Block* s2 : f->blocks[(u32)x]->succs)
        if (s2 == H)
          t = x;
    if (t < 0)
      continue;
    i32 p = prev[h], first = next[h], after = next[(u32)t];
    // ..., p, H, first .. t, after  becomes  ..., p, first .. t, H, after
    if (p >= 0)
      next[(u32)p] = first;
    prev[(u32)first] = p;
    next[(u32)t] = (i32)h;
    prev[h] = t;
    next[h] = after;
    if (after >= 0)
      prev[(u32)after] = (i32)h;
    u32 c = (u32)head[h];
    if (c == h) {
      for (i32 x = first; x >= 0; x = next[(u32)x])
        head[(u32)x] = first;
      c = (u32)first;
    }
    if (after < 0)
      tail[c] = (i32)h;
    rotated = true;
  }
  if (rotated)
    join();
  // chains placed from the entry's (flat CSR adjacency)
  Vec<u32>&adjOff = ls.adjOff, &adjData = ls.adjData, &adjCur = ls.adjCur;
  adjOff.assign(nb + 1, 0);
  for (u32 i = 0; i < es.n; i++)
    if (head[es[i].to] == (i32)es[i].to)
      adjOff[es[i].from + 1]++;
  for (u32 b = 0; b < nb; b++)
    adjOff[b + 1] += adjOff[b];
  adjData.resize(adjOff[nb]);
  adjCur.resize(nb);
  if (nb)
    memcpy(adjCur.p, adjOff.p, (size_t)nb * sizeof(u32));
  for (u32 i = 0; i < es.n; i++)
    if (head[es[i].to] == (i32)es[i].to)
      adjData[adjCur[es[i].from]++] = i;
  Vec<u32>& heap = ls.heap;
  heap.clear();
  auto pushHeap = [&](u32 v) {
    u32 i = heap.n;
    heap.pushFast(v);
    while (i && heap[(i - 1) / 2] > v) {
      heap[i] = heap[(i - 1) / 2];
      i = (i - 1) / 2;
    }
    heap[i] = v;
  };
  auto popHeap = [&]() {
    u32 r = heap[0], v = heap.back();
    heap.pop();
    if (heap.n) {
      u32 i = 0;
      for (;;) {
        u32 l = 2 * i + 1, ri = l + 1, m = i;
        if (l < heap.n && heap[l] < v)
          m = l;
        if (ri < heap.n && heap[ri] < (m == i ? v : heap[m]))
          m = ri;
        if (m == i)
          break;
        heap[i] = heap[m];
        i = m;
      }
      heap[i] = v;
    }
    return r;
  };
  Vec<u8>& placed = ls.placed;
  placed.assign(nb, 0);
  Vec<Block*>& out = ls.out;
  out.clear();
  u32 scan = 0;
  for (u32 c = 0;;) {
    for (i32 x = (i32)c; x >= 0; x = next[(u32)x]) {
      placed[(u32)x] = 1;
      out.pushFast(f->blocks[(u32)x]);
      for (u32 k = adjOff[(u32)x], e = adjOff[(u32)x + 1]; k < e; k++) {
        u32 i = adjData[k];
        if (!placed[es[i].to])
          pushHeap(i);
      }
    }
    i32 pick = -1;
    while (heap.n) {
      u32 i = popHeap();
      if (!placed[es[i].to]) {
        pick = (i32)es[i].to;
        break;
      }
    }
    for (; scan < nb && pick < 0; scan++)
      if (!placed[scan] && head[scan] == (i32)scan)
        pick = (i32)scan;
    if (pick < 0)
      break;
    c = (u32)pick;
  }
  auto trimLayout = [&]() {
    if (nb > 1024) {
      const TrimVec vs[] = {
          TRIM_VEC(ls.freq), TRIM_VEC(ls.es), TRIM_VEC(ls.next), TRIM_VEC(ls.head), TRIM_VEC(ls.tail),
          TRIM_VEC(ls.prev), TRIM_VEC(ls.adjOff), TRIM_VEC(ls.adjData), TRIM_VEC(ls.adjCur), TRIM_VEC(ls.heap),
          TRIM_VEC(ls.placed), TRIM_VEC(ls.out)};
      trimVecs(vs, countof(vs));
    }
  };
  if (out.n != nb) {
    trimLayout();
    return;
  }
  bool same = true;
  for (u32 k = 0; k < nb; k++)
    same &= out[k] == f->blocks[k];
  if (same) {
    trimLayout();
    return;
  }
  for (u32 k = 0; k < nb; k++) {
    f->blocks[k] = out[k];
    out[k]->id = k;
  }
  f->cfgEpoch++;
  trimLayout();
}

// Collapse strongly connected components of Phi nodes whose only external
// operand is a single value v (optimistic Wegman-Zadeck lattice on Phis).
RIVR_NOINLINE void Opt::collapsePhiCycles() {
  Vec<Inst*> phis;
  for (Block* b : f->blocks)
    for (Inst* i : b->insts) {
      if (i->dead)
        continue;
      if (i->op != Op::Phi)
        break;
      phis.push(i);
    }
  u32 np = phis.n;
  if (np < 2)
    return;
  Vec<i32> pid;
  pid.assign(f->nextId, -1);
  for (u32 k = 0; k < np; k++)
    pid[phis[k]->id] = (i32)k;
  Inst* const OVER = (Inst*)(uintptr_t)1;
  Vec<Inst*> val;
  val.assign(np, nullptr);
  Vec<u32> wl;
  Vec<u8> inWl;
  wl.reserve(np);
  inWl.assign(np, 1);
  for (u32 k = 0; k < np; k++)
    wl.push(k);
  u32 head = 0;
  while (head < wl.n) {
    u32 k = wl[head++];
    inWl[k] = 0;
    Inst* p = phis[k];
    Inst* v = nullptr;
    for (Inst* a : p->args) {
      Inst* av = (a->op == Op::Phi && a->id < pid.n && pid[a->id] >= 0) ? val[(u32)pid[a->id]] : a;
      if (!av)
        continue;
      if (av == OVER) {
        v = OVER;
        break;
      }
      if (!v)
        v = av;
      else if (v != av) {
        v = OVER;
        break;
      }
    }
    if (v != val[k]) {
      val[k] = v;
      for (Inst* u : p->users)
        if (!u->dead && u->op == Op::Phi && u->id < pid.n && pid[u->id] >= 0) {
          u32 uk = (u32)pid[u->id];
          if (!inWl[uk]) {
            inWl[uk] = 1;
            wl.push(uk);
          }
        }
    }
  }
  for (u32 k = 0; k < np; k++) {
    Inst* v = val[k];
    if (v && v != OVER && !phis[k]->dead) {
      replace(phis[k], v);
      kill(phis[k]);
    }
  }
}

PassStat passStat[PS_COUNT] = {
#define X(n) {#n},
    OPT_PASSES(X)
#undef X
};
thread_local PassCounts passCounts[PS_COUNT];

bool disablePass(std::string_view name) {
  for (PassStat& p : passStat)
    if (name == p.name)
      return p.off = true;
  return false;
}

void printPassStats(FILE* out) {
  for (u32 i = 0; i < PS_COUNT; i++)
    if (passCounts[i].calls)
      fprintf(out, "opt-pass %s calls=%u changed=%u\n", passStat[i].name, passCounts[i].calls, passCounts[i].hits);
}

// What the passes since the last call changed is cleaned up; the width bounds
// stay where no value was renumbered.
RIVR_NOINLINE bool Opt::clean(bool cyclic) {
  if (!changed)
    return false;
  bool keepW = wEpoch == irEpoch;
  u32 prevNext = f->realIds;
  irCleanup(f, cyclic);
  if (keepW && f->realIds == prevNext)
    wEpoch = irEpoch;
  changed = false;
  return true;
}

RIVR_NOINLINE void Opt::tidy() {
  if (M->level < 2) {
    changed = false;
    PASS(simplify);
    if (changed)
      irCleanup(f, false);
    return;
  }
  // what narrowing leaves is simplified again
  for (u32 round = 0; round < 4; round++) {
    changed = false;
    PASS(collapsePhiCycles);
    PASS(simplify);
    PASS(foldBranches);
    PASS(cse);
    clean();
    PASS(narrow);
    if (!clean())
      break;
  }
}

namespace {

struct TableLoad {
  u32 g;
  Inst* idx;
  u64 stride;
  i64 baseOff;
  u8 size;
  bool sign;
};

bool peelGlobal(Opt& O, Inst* x, u32& g, i64& off) {
  i64 d = 0, k;
  while (x->op != Op::Global) {
    Inst* y = splitAddConst(x, k);
    if (y == x)
      return false;
    d += k;
    x = y;
  }
  const Global& gl = O.M->globals[(u32)x->imm];
  if (gl.sect != Global::RODATA || gl.refs.n || !gl.data.n)
    return false;
  g = (u32)x->imm;
  off += d;
  return true;
}

RIVR_NOINLINE bool matchTableLoad(Opt& O, Inst* L, TableLoad& tl) {
  if (!L || L->dead || L->op != Op::Load || L->vol || L->ty != IT_W || !L->size || L->size > 8)
    return false;
  i64 baseOff, off;
  Inst* a = splitAddConst(L->args[0], baseOff);
  if (a->op != Op::Add || a->args.n != 2)
    return false;
  u32 g = 0;
  Inst* scaled = nullptr;
  if (peelGlobal(O, a->args[0], g, baseOff))
    scaled = a->args[1];
  else if (peelGlobal(O, a->args[1], g, baseOff))
    scaled = a->args[0];
  else
    return false;
  scaled = splitAddConst(scaled, off);
  baseOff += off;
  Inst* idx = scaled;
  u64 stride = 1;
  if (scaled->op == Op::Shl && scaled->args.n == 2 && Opt::isC(scaled->args[1]) && !isFloatTy(scaled->args[1]->ty) &&
      (u64)scaled->args[1]->imm < 64) {
    idx = scaled->args[0];
    stride = 1ull << (u32)scaled->args[1]->imm;
  } else if (scaled->op == Op::Mul && scaled->args.n == 2 && Opt::isC(scaled->args[1]) && !isFloatTy(scaled->args[1]->ty) &&
             scaled->args[1]->imm > 0) {
    idx = scaled->args[0];
    stride = (u64)scaled->args[1]->imm;
  }
  if (!idx || idx->dead || idx->ty != IT_W || Opt::isC(idx))
    return false;
  const Global& gl = O.M->globals[g];
  if (baseOff < 0 || (u64)baseOff + L->size > gl.data.n)
    return false;
  tl = TableLoad{g, idx, stride, baseOff, L->size, L->sign};
  return true;
}

}  // namespace

// A switch on a value loaded from a constant table (also through phis, as an
// interpreter's 'goto *table[op]') becomes one on the table's index: one
// jump table instead of two lookups. No index is outside of the table.
RIVR_NOINLINE void Opt::composeSwitches() {
  for (Block* b : f->blocks)
    composeSwitch(b);
}

RIVR_NOINLINE bool Opt::composeSwitch(Block* b) {
  Inst* t = b->term();
  if (!t || t->op != Op::Switch || t->args[0]->ty != IT_W)
    return false;
  TableLoad T{}, l;
  auto fromTable = [&](Inst* x) {
    if (!matchTableLoad(*this, x, l) || (T.idx && (l.g != T.g || l.stride != T.stride || l.baseOff != T.baseOff ||
                                                   l.size != T.size || l.sign != T.sign)))
      return false;
    T = l;
    return true;
  };
  Vec<Inst*> phis, made;
  Vec<u32> at;  // by id: the phi's place in phis + 1
  at.assign(f->nextId, 0);
  auto visit = [&](Inst* x) {
    if (x->op != Op::Phi)
      return fromTable(x);
    if (!at[x->id]) {
      phis.push(x);
      at[x->id] = phis.n;
    }
    return true;
  };
  if (!visit(t->args[0]))
    return false;
  for (u32 k = 0; k < phis.n; k++)
    for (Inst* a : phis[k]->args)
      if (!visit(a))
        return false;
  // an entry further on also has negative indices
  if (!T.idx || (u64)T.baseOff >= T.stride)
    return false;
  u64 n = (M->globals[T.g].data.n - (u64)T.baseOff - T.size) / T.stride + 1;
  if (n > 2 * (u64)(t->args.n - 1))
    return false;
  Vec<Pair<i64, Block*>> cases;
  for (u32 k = 1; k < t->args.n; k++)
    cases.push(makePair(t->args[k]->imm, b->succs[k]));
  msort(cases, [](const Pair<i64, Block*>& x, const Pair<i64, Block*>& y) { return x.first < y.first; });
  Vec<Block*> to;
  to.push(b->succs[0]);
  for (u64 k = 0; k < n; k++) {
    u64 raw;
    if (!rodata(T.g, T.baseOff + (i64)(k * T.stride), T.size, raw))
      return false;
    i64 v = canonW(extConst((i64)raw, T.size * 8, T.sign), M->wordBits);
    u32 lo = 0, hi = cases.n;
    while (lo < hi) {
      u32 mid = (lo + hi) / 2;
      if (cases[mid].first < v)
        lo = mid + 1;
      else
        hi = mid;
    }
    to.push(lo < cases.n && cases[lo].first == v ? cases[lo].second : to[0]);
  }
  auto index = [&](Inst* x) {
    if (x->op == Op::Phi)
      return made[at[x->id] - 1];
    fromTable(x);
    return l.idx;
  };
  for (Inst* p : phis) {
    made.push(f->newInst(Op::Phi, IT_W, p->bb, p->loc));
    p->bb->insts.insert(0, made.back());
  }
  for (u32 k = 0; k < phis.n; k++)
    for (Inst* a : phis[k]->args)
      addArg(made[k], index(a));
  Inst* v = index(t->args[0]);
  // the edges again, with the values their phis had
  Vec<Pair<Inst*, Inst*>> vals;
  while (b->succs.n) {
    Block* s = b->succs.back();
    u32 e = 0;
    while (s->preds[e] != b)
      e++;
    bool last = true;
    for (u32 k = 0; k + 1 < b->succs.n; k++)
      last &= b->succs[k] != s;
    if (last)
      for (Inst* p : s->insts)
        if (!p->dead && p->op == Op::Phi)
          vals.push(makePair(p, p->args[e]));
    removeEdge(f, b, s);
  }
  dropArgs(t);
  addArg(t, v);
  t->imm = (i64)n;
  for (u32 k = 0; k < to.n; k++) {
    if (k)
      addArg(t, constBefore(t, (i64)(k - 1), IT_W));
    irAddEdge(b, to[k]);
    for (auto& pv : vals)
      if (pv.first->bb == to[k])
        addArg(pv.first, pv.second);
  }
  f->cfgEpoch++;
  irEpoch++;
  return changed = true;
}

// late: after the loop transformations, no slots; mem: with load forwarding
// and narrowing (not after copies of only tests and pure operations)
RIVR_NOINLINE void Opt::fixpoint(bool late, bool mem) {
  if (M->level < 2) {
    changed = false;
    PASS(sroa);
    PASS(promote);
    if (changed)
      irCleanup(f);
    for (u32 round = 0; round < 8; round++) {
      changed = false;
      PASS(simplify);
      PASS(foldBranches);
      PASS(mergeBlocks);
      PASS(forward);
      if (!changed)
        break;
      irCleanup(f);
      if (f->hasEh && pruneDeadEh(f)) {
        irCleanup(f);
        if (!f->hasEh) {
          changed = false;
          PASS(sroa);
          PASS(promote);
          if (changed)
            irCleanup(f);
        }
      }
    }
    changed = false;
    PASS(cse);
    if (changed) {
      PASS(simplify);
      irCleanup(f);
    }
    return;
  }
  bool didAny = false;
  u32 maxRounds = M->jitFast ? 1u : 2u;
  for (u32 round = 0; round < maxRounds; round++) {
    // passes that found next to nothing in a second round, for 2% of the compile, run in the first
    bool any = false, first = !round;
    u64 c = f->cfgEpoch;
    // the flow graph is cleaned up where the passes since the last time changed it
    auto cleanCfg = [&]() {
      bool cfg = f->cfgEpoch != c;
      if (cfg) {
        any |= clean();
        c = f->cfgEpoch;
      }
      return cfg;
    };
    changed = false;
    PASS(simplify);
    PASS(dominatingConditions);
    PASS(foldBranches);
    cleanCfg();
    PASS(mergeBlocks);
    PASS(forward);
    cleanCfg();
    if (f->hasEh && pruneDeadEh(f)) {
      changed = true;
      any |= clean();
      c = f->cfgEpoch;
    }
    if (PASS(cse) && !first) {
      PASS(dominatingConditions);
      PASS(foldBranches);
      cleanCfg();
      PASS(mergeBlocks);
    }
    PASS(hoistCommon);
    if (!late) {
      if (first)
        PASS(inlineMemCalls);
      PASS(sroa);
      PASS(promote);
    }
    if (mem && first)
      PASS(forwardLoads);
    PASS(thread);
    any |= clean();
    u64 c4 = c = f->cfgEpoch;
    if (first) {
      PASS(boundedIncrements);
      PASS(mergeConditions);
    }
    if (cleanCfg())
      PASS(mergeBlocks);
    c = f->cfgEpoch;
    PASS(ifConvert);
    if (cleanCfg()) {
      PASS(mergeBlocks);
      PASS(simplify);
      any |= clean();
    } else if (f->cfgEpoch != c4)
      any |= clean();
    if (mem) {
      PASS(narrow);
      if (first)
        PASS(narrowLoads);
      any |= clean();
    }
    didAny |= any;
    changed = any;
    if (!any)
      break;
  }
  if (didAny && !f->cleanCyclic)
    irCleanup(f, true);
}

// -Os and -O1 leave out what copies code for speed: vector loops (with their
// scalar remainders), unrolling that grows, rotation, DFA path copies
// After a pass that changed the function: its dead code goes, and what else
// its changes call for.
RIVR_NOINLINE void Opt::follow(After a) {
  irCleanup(f, false);
  if (a == RELOAD) {
    if (PASS(forwardLoads))
      irCleanup(f, false);
    tidy();
  } else if (a == TIDY)
    tidy();
  else if (a != CLEAN)
    fixpoint(a != FIX, a != FIX_PURE);
}

RIVR_NOINLINE void Opt::combineAccesses(bool consts) {
  for (Block* b : f->blocks) {
    combineLoads(b);
    combineStores(b);
    combineCopies(b);
    if (consts)
      combineConstStores(b);
  }
}

void Opt::runFast() {
  laneReads = false;
  if (!f->blocks.n)
    return;
  if (f->hasEh && pruneDeadEh(f))
    irCleanup(f);
  changed = false;
  PASS(sroa);
  PASS(promote);
  if (changed)
    irCleanup(f, false);
  changed = false;
  PASS(simplify);
  PASS(foldBranches);
  PASS(mergeBlocks);
  PASS(forward);
  if (changed)
    irCleanup(f, false);
  setZeroAbove();
}

void Opt::run() {
  laneReads = false;
  if (!f->blocks.n)
    return;
  if (f->hasEh && pruneDeadEh(f))
    irCleanup(f);
  auto verify = [&](const char* stage) {
    if (M->verifyIr)
      irVerify(*M, f, stage);
  };
  bool full = !lean() && !M->jitFast, vec = full && (M->features & FT_VEC) && M->vec.regs;
  postVec = !full || !hasLoops();
  fixpoint();
  verify("opt-scalar");
  i32 unswitchBudget = -1;
  if (full) {
    // Split invariant branches while the vectorizer still sees counted loop headers.
    if (vec && PASS(unswitchLoops, unswitchBudget, true))
      follow(FIX);
    if (PASS(combineAccesses, false))
      follow(CLEAN);
    if (PASS(hoistInvariants, true))
      follow(TIDY);
  }
  if (vec)
    setZeroAbove();
  bool dirty = vec && PASS(vectorizeOuter, true);
  dirty |= full && PASS(vectorize);  // the inner loops left, by what vectorizeOuter knew of their values
  if (dirty) {
    forgetDemand();
    irCleanup(f, false);  // nests of scalable vectors leave the old loops behind
  }
  if (vec) {
    dirty |= PASS(vectorizeOuter, false);
    for (u32 round = 0; round < 4 && PASS(unrollLoops, DRIVEN); round++)
      follow(FIX);
    dirty |= PASS(vectorizeSearches);
  }
  postVec = true;
  if (full && (M->features & FT_FSELECT) && PASS(ifConvert)) {
    follow(CLEAN);
    dirty = true;
  }
  if (!M->jitFast && ((M->features & (FT_CRC32 | FT_CRC32C)) || full) && PASS(recognizeCrc32)) {
    follow(FIX);
    dirty = true;
  }
  for (u32 k = 0; k < 4 && full && PASS(splitTrips); k++) {
    follow(FIX);
    dirty = true;
  }
  // unrolled code simplified may decide further loops (-Os: those that
  // shrink, unroll())
  for (u32 round = 0; !M->jitFast && round < 4; round++) {
    bool any = PASS(unrollLoops);
    if (!any && !dirty)
      break;
    dirty = false;
    follow(FIX);
  }
  if (full) {
    if (PASS(rotateLoops))
      follow(FIX_PURE);
    if (vec && PASS(hoistOuterVRed))
      follow(FIX);
    if (PASS(promoteLoops))
      follow(RELOAD);
    if (PASS(sinkLoopStores))
      follow(RELOAD);
    if (PASS(unrollLoops, SHORT))
      follow(FIX_PURE);
    if (PASS(hoistInvariants))
      follow(RELOAD);
    if (PASS(unswitchLoops, unswitchBudget, false)) {
      follow(FIX_PURE);
      // loops without the branches may be short enough
      if (PASS(unrollLoops, SHORT)) {
        follow(FIX_PURE);
        if (PASS(hoistInvariants)) {
          follow(RELOAD);
          if (PASS(unswitchLoops, unswitchBudget, false))
            follow(FIX_PURE);
        }
      }
    }
    if (PASS(hoistInvariants))
      follow(RELOAD);
    if (step(PS_unrollRuntime, [&] { return unrollRuntime(*M, f); })) {
      forgetDemand();
      follow(FIX_LATE);
    }
  }
  bool jitHeavy = M->jitFast && (f->blocks.n > 64 || f->nextId > 1024);
  if (M->level >= 2) {
    if (!full && (!M->jitFast || (!jitHeavy && hasLoops())) && PASS(hoistInvariants))
      follow(RELOAD);
    verify("opt-loops");
    if (!M->jitFast) {
      if (PASS(strengthReduce))
        follow(TIDY);
      if (PASS(reassociateByRank))
        follow(TIDY);
    }
  }
  if (full) {
    if (PASS(dfaThread))
      follow(FIX_LATE);
    // branches decided by ranges known on edges, once range compares and
    // the DFA paths have their shape
    threadBudget = -1;
    idle[PS_thread] = {};
    if (PASS(thread))
      follow(FIX_PURE);
  }
  if (M->level >= 2 && !M->jitFast) {
    verify("opt-control");
    changed = false;
    bool any = false, lateLoads = false;
    if (step(PS_forwardLoads, [&] { any = loads(M->size < 2); return changed; })) {
      lateLoads = true;
      follow(TIDY);
      if (PASS(dominatingConditions) | PASS(foldBranches)) {
        PASS(mergeBlocks);
        follow(TIDY);
      }
    }
    // copies of vectors before a merge makes phis of their words
    if (full && (M->features & FT_VEC) && PASS(wholeCopies)) {
      follow(CLEAN);
      if (PASS(forwardLoads))
        lateLoads = true;
      PASS(promoteVectors);
      follow(CLEAN);
    }
    if (M->size < 2 && any && PASS(loadPRE)) {
      follow(CLEAN);
      // A load phi can make a repeated branch decidable on one edge, and CSE'd addresses expose redundant loads.
      if (full && PASS(thread))
        follow(CLEAN);
      if (PASS(forwardLoads)) {
        lateLoads = true;
        follow(TIDY);
        if (PASS(dominatingConditions) | PASS(foldBranches)) {
          PASS(mergeBlocks);
          follow(TIDY);
        }
      }
      tidy();
    }
    if (lateLoads) {
      bool ch = PASS(narrow);
      if (PASS(narrowLoads))
        ch = true;
      if (ch)
        follow(CLEAN);
    }
    if (full && PASS(sinkLoopStores))
      follow(RELOAD);
  }
  if (full && PASS(replaceArrayRefs)) {
    follow(TIDY);
    if (PASS(reassociateByRank))
      follow(TIDY);
  }
  if (M->level >= 2 && !M->jitFast && PASS(composeSwitches))
    irCleanup(f);
  changed = false;
  if (M->level >= 2 && (!M->jitFast || (!jitHeavy && hasLoops()))) {
    PASS(deadStores);
    dseIn.reset();
  }
  PASS(combineAccesses, true);
  if (changed)
    follow(CLEAN);
  if (M->level >= 2 && !M->jitFast && (PASS(narrowCompares) | PASS(narrowDivisions))) {
    PASS(narrow);
    follow(CLEAN);
  }
  if (!M->jitFast && PASS(pairDivisions))
    follow(CLEAN);
  if ((M->features & FT_PREFETCH) && !M->size && M->level >= 3 && PASS(prefetchLoops))
    follow(CLEAN);
  if (f->hasEh && pruneDeadEh(f)) {
    irCleanup(f);
    if (!f->hasEh && M->level >= 2) {
      changed = false;
      PASS(simplify);
      if (changed)
        irCleanup(f);
    }
  }
  verify("opt-memory");
  if (full && (M->features & FT_VEC)) {
    bool joined = step(PS_slpVectorize, [&] { return slpVectorize(*M, f); });
    if (joined)
      forgetDemand();
    joined |= PASS(wholeCopies);
    if (joined)
      follow(CLEAN);
    if (joined || vecSlots()) {
      // copies as vectors may read what vector loops wrote
      changed = false;
      if (M->vec.casts)
        PASS(promoteVectors);
      PASS(forwardLoads);
      PASS(promoteVectors);
      if (changed) {
        follow(CLEAN);
        PASS(deadStores);
        dseIn.reset();
        follow(CLEAN);
      }
      verify("opt-slp");
    }
    if (M->vec.lanes && vecSlots()) {
      laneReads = true;
      loadsEpoch = ~0ull;
      idle[PS_forwardLoads] = {};
      if (PASS(forwardLoads)) {
        follow(CLEAN);
        PASS(deadStores);
        dseIn.reset();
        follow(CLEAN);
      }
      if (PASS(laneSums))
        follow(TIDY);
    }
    if (M->vec.splatLane && M->vec.lanes && PASS(splatLanes))
      follow(TIDY);
  } else if (M->jitFast && !lean() && (M->features & FT_VEC) && M->vec.regs && f->slots.n && !f->hasEh && !f->hasTraps && vecSlots()) {
    changed = false;
    PASS(promoteVectors);
    if (changed) {
      follow(CLEAN);
      PASS(deadStores);
      dseIn.reset();
      follow(CLEAN);
    }
  }
  // excess precision: a register stack, or a unit that is not pipelined
  if (M->assoc && !M->size && !M->jitFast && !M->softFloat && !M->excess && M->latFAdd != 1 && PASS(splitSums))
    follow(CLEAN);
  // from -O2 on, as GCC's default (or per-function override f->contract)
  if ((f->contract < 0 ? M->contract : f->contract != 0) && M->level >= 2 && PASS(contract))
    follow(CLEAN);
  if (splitCritical())
    follow(CLEAN);
  if (!f->cleanCyclic)
    irCleanup(f, true);
  if (M->level >= 2) {
    earlyCallTargets();
    phiUsesFirst();
  }
  setZeroAbove();
}

void Opt::trimScratch() {
  preValid = false;
  trimNestedVec(dseIn, 64, 1024);
  trimNestedVec(feedBits, 64, 1024);
  rpo = {};
  order = {};
  idom = {};
  const TrimVec vecs[] = {
      TRIM_VEC(btab),
      TRIM_VEC(simpWl),
      TRIM_VEC(simpIn),
      TRIM_VEC(rank),
      TRIM_VEC(phiNo),
      TRIM_VEC(seenAt),
      TRIM_VEC(treeAt),
      TRIM_VEC(height),
      TRIM_VEC(fedMemo),
      TRIM_VEC(outerLoop),
      TRIM_VEC(headerList),
      TRIM_VEC(firstKid),
      TRIM_VEC(nextSib),
      TRIM_VEC(ents),
      TRIM_VEC(heads),
      TRIM_VEC(dfaMade),
      TRIM_VEC(slotEscapes),
      TRIM_VEC(slotReachBits),
      TRIM_VEC(slotBit),
      TRIM_VEC(objMark),
      TRIM_VEC(sideInsts),
      TRIM_VEC(objAddrs),
      TRIM_VEC(objFound),
      TRIM_VEC(addrSeen),
      TRIM_VEC(aoVal),
      TRIM_VEC(aoWalk),
      TRIM_VEC(blkMem),
      TRIM_VEC(scrMemOps),
      TRIM_VEC(preLoads),
      TRIM_VEC(preFirst),
      TRIM_VEC(scrDem),
      TRIM_VEC(scrByte),
      TRIM_VEC(scrByte2),
      TRIM_VEC(scrU32),
      TRIM_VEC(scrU32b),
      TRIM_VEC(scrI32),
      TRIM_VEC(scrI32b),
      TRIM_VEC(scrI16),
      TRIM_VEC(scrU64),
      TRIM_VEC(scrBlocks),
      TRIM_VEC(scrBlocks2),
      TRIM_VEC(scrInsts),
      TRIM_VEC(scrInsts2),
      TRIM_VEC(scrInsts3),
      TRIM_VEC(scrWl),
      TRIM_VEC(scrFacts),
      TRIM_VEC(scrHEnts),
      TRIM_VEC(scrBytes),
      TRIM_VEC(scrBytes2),
      TRIM_VEC(dseOps),
      TRIM_VEC(unrollEnv),
      TRIM_VEC(unrollSlotOf),
      TRIM_VEC(unrollMap),
      TRIM_VEC(stretchOf),
  };
  trimVecs(vecs, countof(vecs));
  idVecTrim();
  if (!aoVal.n || (size_t)aoSeen.cap * sizeof(u32) > 16384) {
    aoVal.reset();
    aoSeen.reset();
    aoGen = 0;
  }
  if (!seenAt.n)
    stamp = 0;
  if (!treeAt.n && !fedMemo.n)
    tree = 0;
  if (!aoSeen.n)
    aoGen = 0;
}

Opt& getOpt(IRModule& m, IRFunc* f) {
  struct OptHolder {
    Opt* p = nullptr;
    ~OptHolder() { delete p; }
  };
  static thread_local OptHolder pool;
  if (!pool.p) {
    pool.p = new Opt(m, f);
    return *pool.p;
  }
  Opt& o = *pool.p;
  o.M = &m;
  o.f = f;
  o.resetEpochs();
  optConstCache.clear();
  if (o.stamp > 0x7fffffffu) {
    o.seenAt.fill(0);
    o.stamp = 0;
  }
  if (o.tree > 0x7fffffffu) {
    o.treeAt.fill(0);
    o.fedMemo.fill(0);
    o.tree = 0;
  }
  o.extPath.clear();
  o.knownMem.clear();
  return o;
}

static bool dropSlotEnds(IRFunc* f);

// after the generic expansion (-O1): its shifts, masks and constants
// simplified, shared and narrowed like the optimizer's own code; the
// address induction variables by the target's address modes
void Opt::finish(u32 level) {
  expanded = true;
  follow(TIDY);
  if (PASS(foldBranches)) {
    mergeBlocks();
    follow(TIDY);
  }
  if (level >= 2) {
    bool jitHeavy = M->jitFast && (f->blocks.n > 64 || f->nextId > 1024);
    bool doLoopLate = !M->jitFast || (!jitHeavy && hasLoops());
    if (doLoopLate) {
      preheaders();
      if (PASS(reduceIVs))
        follow(TIDY);
      if (M->features & FT_CLOOP) {
        setZeroAbove();
        if (PASS(countedLoops))
          follow(TIDY);
      }
      if (PASS(lftr))
        follow(TIDY);
    }
    if (!M->jitFast) {
      if (M->balance && !M->size && PASS(balanceSums))
        follow(CLEAN);
      if (PASS(placeSteps))
        follow(CLEAN);
      preheaders();
      if (PASS(hoistInvariants))
        follow(CLEAN);
      PASS(placeLate);
    }
    // Narrow SExt -> ZExt when a single-predecessor unsigned range check proves the sign bit is 0
    // (catches SExt instructions sunk into guarded blocks by placeLate after narrowCompares).
    bool guardedExt = false;
    for (Block* b : f->blocks) {
      if (b->preds.n != 1 || !b->insts.n)
        continue;
      Block* p = b->preds[0];
      Inst* br = p->term();
      if (!br || br->op != Op::CondBr || br->tgt[0] == br->tgt[1])
        continue;
      bool taken = br->tgt[0] == b;
      Inst* conds[2] = {br->args[0], nullptr};
      u32 nc = 1;
      if (taken && conds[0]->op == Op::And && conds[0]->args.n == 2) {
        conds[1] = conds[0]->args[1];
        conds[0] = conds[0]->args[0];
        nc = 2;
      }
      for (u32 ci = 0; ci < nc; ci++) {
        Inst* c = conds[ci];
        if (!c || c->dead || c->args.n != 2 || c->args[0]->ty != IT_W)
          continue;
        if (M->wordBits == 64 && ((taken && c->op == Op::Eq) || (!taken && c->op == Op::Ne)) && !c->imm) {
          Inst* rx = nullptr;
          bool rxZExt = false;
          for (u32 side = 0; side < 2 && !rx; side++) {
            Inst *ex = c->args[side], *ov = c->args[1 - side];
            if ((ex->op == Op::SExt || ex->op == Op::ZExt) && ex->imm > 0 && ex->imm <= 32 && ex->args[0] == ov) {
              rx = ov;
              rxZExt = ex->op == Op::ZExt;
            }
          }
          if (rx) {
            for (Inst* i : b->insts)
              if (!i->dead && i->op == Op::FToI && i->ty == IT_W && !i->imm &&
                  i->args[0]->op == Op::IToF && i->args[0]->ty == IT_F64 && i->args[0]->args.n == 1 &&
                  i->args[0]->args[0] == rx && i->sign == i->args[0]->sign && (i->sign || rxZExt)) {
                replace(i, rx);
                guardedExt = true;
              }
          }
        }
        Inst* x = nullptr;
        u64 lim = 0;
        bool strict = false;
        u32 cw = c->imm == 32 ? 32u : M->wordBits;
        u64 cm = lowMask(cw);
        if (taken && (c->op == Op::LtU || c->op == Op::LeU) && isC(c->args[1])) {
          x = c->args[0];
          lim = (u64)c->args[1]->imm & cm;
          strict = c->op == Op::LtU;
        } else if (!taken && (c->op == Op::LtU || c->op == Op::LeU) && isC(c->args[0])) {
          x = c->args[1];
          lim = (u64)c->args[0]->imm & cm;
          strict = c->op == Op::LeU;
        }
        if (!x || isC(x))
          continue;
        for (Inst* i : b->insts) {
          if (i->dead || i->op != Op::SExt || i->ty != IT_W || i->args[0] != x || i->imm <= 0 || (u32)i->imm > cw ||
              (u32)i->imm >= M->wordBits)
            continue;
          u64 half = 1ull << ((u32)i->imm - 1);
          if (strict ? lim <= half : lim < half) {
            i->op = Op::ZExt;
            guardedExt = true;
          }
        }
      }
    }
    if (guardedExt)
      irEpoch++;
    if (guardedExt || (!M->jitFast && PASS(narrowCompares))) {  // of expanded minima and guarded extensions
      PASS(narrow);
      follow(CLEAN);
    }
  }
  // the edge blocks kept for slot ends are bypassed where they are empty now
  if (M->jitFast) {
    if (f->slots.n)
      dropSlotEnds(f);
  } else {
    Vec<u8> emptied;
    if (colorSlots(f, emptied)) {
      forward(&emptied);
      follow(CLEAN);
    }
  }
  if (PASS(collapsePhiBlocks))
    follow(CLEAN);
  if (!f->cleanCyclic)
    irCleanup(f, true);
  layout();
  sinkCompares();
  setZeroAbove();
  trimScratch();
}

void tidyExpanded(IRModule& m, IRFunc* f, u32 level) {
  if (level)
    getOpt(m, f).finish(level);
}

void knownZeros(IRModule& m, IRFunc* f) {
  getOpt(m, f).setZeroAbove();
}

void signedSteps(IRModule& m, IRFunc* f) { getOpt(m, f).signedSteps(); }

static bool dropSlotEnds(IRFunc* f) {
  bool any = false;
  for (Block* b : f->blocks) {
    u32 k = 0;
    for (Inst* i : b->insts)
      if (i->op != Op::SlotEnd)
        b->insts[k++] = i;
    any |= k < b->insts.n;
    b->insts.resize(k);
  }
  irEpoch += any;
  return any;
}

void optimize(IRModule& m, IRFunc* f, u32 level) {
  if (!level) {
    dropSlotEnds(f);  // of IR that was optimized before it was written
    return;
  }
  Opt& o = getOpt(m, f);
  o.run();
  o.trimScratch();
}

void optimizeFast(IRModule& m, IRFunc* f) {
  Opt& o = getOpt(m, f);
  o.runFast();
  if (f->slots.n)
    dropSlotEnds(f);
  o.trimScratch();
}

// Stack slot coloring (Chaitin, "Register allocation & spilling via graph
// coloring", 1982, applied to slots): a slot is live from each use
// of its address (through address arithmetic: a load, store, call, any
// effect) forward to its SlotEnd markers, a dataflow over the CFG; a slot
// whose address only loads and stores use also only up to its last use.
// Slots live at one point interfere (Chaitin et al., "Register allocation
// via coloring", 1981), colored greedily, the largest slot first.
bool colorSlots(IRFunc* f, Vec<u8>& emptied) {
  if (f->hasEh || f->hasTraps || f->returnsTwice) {
    emptied.assign(f->blocks.n, 0);
    return dropSlotEnds(f);
  }
  u32 ns = f->slots.n, nb = f->blocks.n;
  if (!ns)
    return false;
  Vec<Inst*> addrs, work, occs;
  for (Block* b : f->blocks)
    for (Inst* i : b->insts)
      if (!i->dead && i->op == Op::Slot && f->slots[(u32)i->imm].size)
        addrs.push(i);
  msort(addrs, [](Inst* a, Inst* b) { return a->imm < b->imm; });
  // candidates by slot (those with uses), whether their address escapes,
  // and by instruction the chain of the candidates whose address it uses,
  // (candidate, next) in link
  Vec<i32> cand;
  cand.assign(ns, -1);
  Vec<u32> slot, stamp, head;
  Vec<u8> esc;
  stamp.assign(f->nextId, 0);
  head.assign(f->nextId, 0);
  Vec<Pair<u32, u32>> link;
  link.add();
  for (u32 k = 0; k < addrs.n; k++) {
    u32 s = (u32)addrs[k]->imm, mark = s + 1;
    stamp[addrs[k]->id] = mark;
    work.push(addrs[k]);
    while (work.n) {
      Inst* x = work.back();
      work.pop();
      for (Inst* u : x->users) {
        if (u->dead || u->op == Op::DbgValue || stamp[u->id] == mark)
          continue;
        stamp[u->id] = mark;
        if (isPure(u) && u->op != Op::Load && u->op != Op::VLoad)
          work.push(u);
        else
          occs.push(u);
      }
    }
    if ((k + 1 < addrs.n && addrs[k + 1]->imm == (i64)s) || !occs.n)
      continue;
    cand[s] = (i32)slot.n;
    slot.push(s);
    esc.push((u8)0);
    for (Inst* u : occs) {
      Op o = u->op;
      bool access = o == Op::Load || o == Op::VLoad || o == Op::Prefetch || o == Op::Store || o == Op::VStore;
      for (u32 j = 1; j < u->args.n; j++)
        access &= stamp[u->args[j]->id] != mark;
      esc.back() |= !access;
      link.push(makePair(slot.n - 1, head[u->id]));
      head[u->id] = link.n - 1;
    }
    occs.clear();
  }
  Vec<u32> to;
  to.resize(ns);
  for (u32 s = 0; s < ns; s++)
    to[s] = s;
  // without candidates nothing interferes
  auto color = [&]() {
    u32 n = slot.n, W = (n + 63) / 64;
    auto on = [](u64* v, u32 c) { v[c / 64] |= 1ull << (c % 64); };
    auto off = [](u64* v, u32 c) { v[c / 64] &= ~(1ull << (c % 64)); };
    auto has = [](const u64* v, u32 c) { return (v[c / 64] >> (c % 64) & 1) != 0; };
    auto events = [&](Block* b, auto fn) {
      for (Inst* i : b->insts) {
        if (i->dead)
          continue;
        if (i->op == Op::SlotEnd && cand[(u32)i->imm] >= 0)
          fn((u32)cand[(u32)i->imm], true);
        for (u32 l = head[i->id]; l; l = link[l].second)
          fn(link[l].first, false);
      }
    };
    // per block the candidates it makes live and those it ends; live in and
    // out forward to the fixpoint, and backward the blocks from which a use
    // follows, which limit those that do not escape
    Vec<u64> gen, kill, in, out, use, escs, row, live;
    gen.resize(nb * W);
    kill.resize(nb * W);
    in.resize(nb * W);
    out.resize(nb * W);
    use.resize(nb * W);
    escs.resize(W);
    for (u32 c = 0; c < n; c++)
      if (esc[c])
        on(escs.p, c);
    for (u32 k = 0; k < nb; k++) {
      Block* b = f->blocks[k];
      b->id = k;
      u64 *g = &gen[k * W], *e = &kill[k * W];
      events(b, [&](u32 c, bool end) {
        on(end ? e : g, c);
        off(end ? g : e, c);
        if (!end)
          on(&use[k * W], c);
      });
    }
    const Vec<Block*>& rpo = irRPO(f);
    for (bool again = true; again;) {
      again = false;
      for (Block* b : rpo) {
        u32 at = b->id * W;
        for (u32 w = 0; w < W; w++) {
          u64 iv = in[at + w];
          for (Block* p : b->preds)
            iv |= out[p->id * W + w];
          in[at + w] = iv;
          u64 o = gen[at + w] | (iv & ~kill[at + w]);
          if (o != out[at + w]) {
            out[at + w] = o;
            again = true;
          }
        }
      }
    }
    for (bool again = true; again;) {
      again = false;
      for (u32 r = rpo.n; r-- > 0;) {
        Block* b = rpo[r];
        u32 at = b->id * W;
        for (u32 w = 0; w < W; w++) {
          u64 u = use[at + w];
          for (Block* s : b->succs)
            u |= use[s->id * W + w];
          if (u != use[at + w]) {
            use[at + w] = u;
            again = true;
          }
        }
      }
    }
    // interference: what is live where a candidate becomes live
    row.resize(n * W);
    live.resize(W);
    for (Block* b : f->blocks) {
      u64* m = &use[b->id * W];
      for (u32 w = 0; w < W; w++) {
        m[w] |= escs[w];
        live[w] = in[b->id * W + w] & m[w];
      }
      for (u32 w = 0; w < W; w++)
        for (u64 x = live[w]; x; x &= x - 1)
          for (u32 v = 0; v < W; v++)
            row[(w * 64 + (u32)__builtin_ctzll(x)) * W + v] |= live[v];
      events(b, [&](u32 c, bool end) {
        if (end) {
          off(live.p, c);
        } else if (!has(live.p, c)) {
          for (u32 w = 0; w < W; w++)
            row[c * W + w] |= live[w];
          on(live.p, c);
        }
      });
    }
    Vec<u32> order, rep;
    for (u32 c = 0; c < n; c++)
      order.push(c);
    msort(order, [&](u32 a, u32 b) { return f->slots[slot[a]].size > f->slots[slot[b]].size; });
    // a color's members and what interferes with them
    Vec<u64> mem, crow;
    for (u32 c : order) {
      u32 k = 0;
      for (; k < rep.n; k++) {
        bool clash = has(&crow[k * W], c);
        for (u32 w = 0; w < W && !clash; w++)
          clash = (row[c * W + w] & mem[k * W + w]) != 0;
        if (!clash)
          break;
      }
      if (k == rep.n) {
        rep.push(slot[c]);
        mem.resize(rep.n * W);
        crow.resize(rep.n * W);
      }
      on(&mem[k * W], c);
      for (u32 w = 0; w < W; w++)
        crow[k * W + w] |= row[c * W + w];
      Slot &r = f->slots[rep[k]], &s = f->slots[slot[c]];
      if (rep[k] == slot[c])
        continue;
      to[slot[c]] = rep[k];
      r.align = r.align > s.align ? r.align : s.align;
      s = Slot{0, 1};
    }
  };
  if (slot.n >= 2)
    color();
  // slots nothing uses need no memory; those without a size align the frame
  for (u32 s = 0; s < ns; s++)
    if (cand[s] < 0 && f->slots[s].size)
      f->slots[s] = Slot{0, 1};
  for (DbgVar& v : f->dbgVars)
    if (v.slot >= 0)
      v.slot = cand[v.slot] < 0 ? -1 : (i32)to[v.slot];
  // the blocks that lose ends, by id
  bool any = false;
  emptied.assign(nb, 0);
  for (u32 j = 0; j < nb; j++) {
    Block* b = f->blocks[j];
    b->id = j;
    u32 k = 0;
    for (Inst* i : b->insts) {
      if (i->op == Op::Slot)
        i->imm = to[(u32)i->imm];
      if (i->op != Op::SlotEnd)
        b->insts[k++] = i;
    }
    emptied[j] = k < b->insts.n;
    any |= k < b->insts.n;
    b->insts.resize(k);
  }
  return any;
}
