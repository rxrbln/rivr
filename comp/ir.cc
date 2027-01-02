// rivr - SSA IR utilities: use lists, cleanup, printing
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "graph.h"
#include "fold.h"
#include "scev.h"
#include <cmath>

IRFunc::~IRFunc() = default;

#if defined(__arm__) && defined(__ARM_FP) && !defined(__ARM_PCS_VFP)
#define HOST_PCS __attribute__((pcs("aapcs-vfp")))  // JIT code's floats, whatever the program's ABI
#else
#define HOST_PCS
#endif
template <class T>
struct HostInt {
  HOST_PCS static T mul(T a, T b) { return a * b; }
  HOST_PCS static T div(T a, T b) { return a / b; }
  HOST_PCS static T mod(T a, T b) { return a % b; }
  HOST_PCS static T divmod(T a, T b, T* rem) {
    *rem = a % b;
    return a / b;
  }
};
template <class F>
struct HostFloat {
  HOST_PCS static F sqrt(F a) { return std::sqrt(a); }
  HOST_PCS static F fma(F a, F b, F c) { return std::fma(a, b, c); }
  HOST_PCS static F div(F a, F b) { return a / b; }
  HOST_PCS static F trunc(F a) { return std::trunc(a); }
  HOST_PCS static F floor(F a) { return std::floor(a); }
  HOST_PCS static F ceil(F a) { return std::ceil(a); }
  HOST_PCS static F round(F a) { return std::round(a); }
  HOST_PCS static F rint(F a) { return std::rint(a); }
  HOST_PCS static u32 half(F a) { return (u32)encodeFloat(IT_F16, a); }
  template <class T>
  HOST_PCS static F from(T a) { return (F)a; }
  template <class T>
  HOST_PCS static T to(F a) { return (T)a; }
};
HOST_PCS static float fromHalf(u32 h) { return (float)decodeFloat(IT_F16, h); }

template <class T>
static constexpr u8 hostType() {
  if (std::is_floating_point_v<T>)
    return sizeof(T) == 8 ? IT_F64 : IT_F32;
  return sizeof(T) == 8 ? IT_I64 : IT_W;
}
template <class R, class... A>
static HostHelper host(const char* name, R(HOST_PCS* f)(A...)) {
  return {name, (void*)f, hostType<R>(), sizeof...(A), {hostType<A>()...}};
}

const HostHelper* hostHelper(std::string_view name) {
  using F = HostFloat<float>;
  using D = HostFloat<double>;
  static const HostHelper helpers[] = {
      host("__mulsi3", HostInt<u32>::mul), host("__muldi3", HostInt<u64>::mul),
      host("__divsi3", HostInt<i32>::div), host("__divdi3", HostInt<i64>::div),
      host("__udivsi3", HostInt<u32>::div), host("__udivdi3", HostInt<u64>::div),
      host("__modsi3", HostInt<i32>::mod), host("__moddi3", HostInt<i64>::mod),
      host("__umodsi3", HostInt<u32>::mod), host("__umoddi3", HostInt<u64>::mod),
      host("__divmoddi4", HostInt<i64>::divmod), host("__udivmoddi4", HostInt<u64>::divmod),
      host("__rv_sqrt", D::sqrt), host("__rv_sqrtf", F::sqrt),
      host("__rv_fma", D::fma), host("__rv_fmaf", F::fma),
      host("__rv_fdiv", D::div), host("__rv_fdivf", F::div),
      host("__rv_trunc", D::trunc), host("__rv_truncf", F::trunc),
      host("__rv_floor", D::floor), host("__rv_floorf", F::floor),
      host("__rv_ceil", D::ceil), host("__rv_ceilf", F::ceil),
      host("__rv_round", D::round), host("__rv_roundf", F::round),
      host("__rv_rint", D::rint), host("__rv_rintf", F::rint),
      host("__floatdidf", D::from<i64>), host("__floatdisf", F::from<i64>),
      host("__floatundidf", D::from<u64>), host("__floatundisf", F::from<u64>),
      host("__fixdfdi", D::to<i64>), host("__fixsfdi", F::to<i64>),
      host("__fixunsdfdi", D::to<u64>), host("__fixunssfdi", F::to<u64>),
      host("__truncdfhf2", D::half), host("__truncsfhf2", F::half),
      host("__extendhfsf2", fromHalf)};
  for (const HostHelper& h : helpers)
    if (name == h.name)
      return &h;
  return nullptr;
}

u32 helperFunc(IRModule& m, std::string_view name) {
  if (m.funcBySymN > m.funcs.n) {
    m.funcBySym.clear();
    m.funcBySymN = 0;
  }
  while (m.funcBySymN < m.funcs.n) {
    Sym nm = m.funcs[m.funcBySymN]->name;
    if (nm >= m.funcBySym.n)
      m.funcBySym.resize(nm + 1);
    if (!m.funcBySym[nm])
      m.funcBySym[nm] = m.funcBySymN + 1;
    m.funcBySymN++;
  }
  Sym s = strtab.intern(name);
  if (s < m.funcBySym.n && m.funcBySym[s])
    return m.funcBySym[s] - 1;
  if (const HostHelper* h = m.hostHelpers ? hostHelper(name) : nullptr) {
    IRFunc* f = m.A.make<IRFunc>();
    f->name = s;
    f->index = m.funcs.n;
    f->imported = f->retVal = true;
    auto type = [&](u8 ty) { return ty == IT_I64 && m.wordBits == 64 ? (u8)IT_W : ty; };
    f->retTy = type(h->ret);
    f->nparams = h->nparams;
    for (u32 k = 0; k < f->nparams; k++)
      f->paramTy.push(type(h->param[k]));
    m.funcs.push(f);
    return f->index;
  }
  fatal("internal: runtime helper '%.*s' missing", (int)name.size(), name.data());
}

u32 findGlobal(const IRModule& m, Sym name) {
  for (u32 g = 0; g < m.globals.n; g++)
    if (m.globals[g].name == name)
      return g;
  return ~0u;
}

Inst* irCloneInst(IRFunc* f, Inst* i, Block* b, const Vec<Block*>* bm, bool push) {
  Inst* c = f->newInst(i->op, i->ty, b, i->loc);
  irCopyMeta(c, i);
  if (hasTgt(i->op))
    for (u32 t = 0; t < countof(c->tgt); t++)
      c->tgt[t] = (bm && i->tgt[t]) ? (*bm)[i->tgt[t]->id] : i->tgt[t];
  else
    c->imm = i->imm;
  if (push)
    b->insts.push(c);
  return c;
}
void irCopyRegion(IRFunc* f, const Vec<Block*>& body, const Vec<Block*>& cb, IdVec<Inst*>& map, Block* H, Inst* stop) {
  f->cfgEpoch++;
  IdVec<i32> at;
  at.assign(f->blocks.n, -1);
  for (u32 q = 0; q < body.n; q++)
    at[body[q]->id] = (i32)q;
  auto copyOf = [&](Block* b) { return b->id < at.n && at[b->id] >= 0 ? cb[at[b->id]] : nullptr; };
  auto mapped = [&](Inst* a) { return a->id < map.n && map[a->id] ? map[a->id] : a; };
  Vec<Inst*> xs;
  Vec<u32> end;
  if (map.n < f->nextId)
    map.resize(f->nextId);
  for (u32 q = 0; q < body.n; q++) {
    for (Inst* x : body[q]->insts)
      if (!x->dead && x != stop && !(body[q] == H && x->op == Op::Phi && map[x->id])) {
        Inst* c = irCloneInst(f, x, cb[q], nullptr, true);
        map[x->id] = c;
        xs.push(x);
      }
    end.push(xs.n);
  }
  for (u32 q = 0, n = 0; q < body.n; q++) {
    Block *b = body[q], *d = cb[q];
    for (; n < end[q]; n++) {
      Inst* c = map[xs[n]->id];
      for (Inst* a : xs[n]->args)
        addArg(c, mapped(a));
      if (hasTgt(c->op))
        for (Block*& t : c->tgt)
          if (t && copyOf(t))
            t = copyOf(t);
    }
    if (b != H)
      for (Block* p : b->preds)
        d->preds.push(copyOf(p));
    if (stop && b == stop->bb)
      continue;
    for (u32 e = 0; e < b->succs.n; e++) {
      Block* s = b->succs[e];
      bool seen = copyOf(s) != nullptr;
      d->succs.push(seen ? copyOf(s) : s);
      for (u32 k = 0; k < e; k++)
        seen |= b->succs[k] == s;
      for (u32 k = 0, np = s->preds.n; k < np && !seen; k++) {
        if (s->preds[k] != b)
          continue;
        s->preds.push(d);
        for (Inst* x : s->insts)
          if (!x->dead && x->op == Op::Phi)
            addArg(x, mapped(x->args[k]));
      }
    }
  }
}

static constexpr char opNames[] =
    "const\0"
    "arg\0"
    "slot\0"
    "global\0"
    "func\0"
    "add\0"
    "sub\0"
    "mul\0"
    "divs\0"
    "divu\0"
    "rems\0"
    "remu\0"
    "and\0"
    "or\0"
    "xor\0"
    "shl\0"
    "shrl\0"
    "shra\0"
    "rotl\0"
    "rotr\0"
    "neg\0"
    "not\0"
    "bswap\0"
    "clz\0"
    "ctz\0"
    "popcnt\0"
    "bitrev\0"
    "zbytes\0"
    "crc32\0"
    "clmul\0"
    "clmulh\0"
    "uaddsat\0"
    "abs\0"
    "smin\0"
    "smax\0"
    "umin\0"
    "umax\0"
    "eq\0"
    "ne\0"
    "lts\0"
    "les\0"
    "ltu\0"
    "leu\0"
    "sext\0"
    "zext\0"
    "load\0"
    "store\0"
    "phi\0"
    "call\0"
    "syscall\0"
    "callind\0"
    "br\0"
    "condbr\0"
    "ret\0"
    "switch\0"
    "jumptable\0"
    "countset\0"
    "countbr\0"
    "fadd\0"
    "fsub\0"
    "fmul\0"
    "fdiv\0"
    "fneg\0"
    "feq\0"
    "fne\0"
    "flt\0"
    "fle\0"
    "itof\0"
    "ftoi\0"
    "fconv\0"
    "fsqrt\0"
    "fabs\0"
    "fmin\0"
    "fmax\0"
    "fma\0"
    "fround\0"
    "frint\0"
    "bitcast\0"
    "ext64\0"
    "trunc64\0"
    "mulhu\0"
    "mulhs\0"
    "mulhrs\0"
    "select\0"
    "callres\0"
    "dbg\0"
    "vlen\0"
    "vload\0"
    "vstore\0"
    "vsplat\0"
    "vall\0"
    "vfirst\0"
    "vloaded\0"
    "vlanes\0"
    "vred\0"
    "vdot\0"
    "viota\0"
    "valignctl\0"
    "vrealign\0"
    "vunpack\0"
    "vperm\0"
    "vnarrow\0"
    "vzip\0"
    "vdotb\0"
    "vreverse\0"
    "vextract\0"
    "vpack\0"
    "vmach\0"
    "vmachmem\0"
    "vswap\0"
    "prefetch\0"
    "vfield\0"
    "build_error\0"
    "sp\0"
    "pc\0"
    "bsp\0"
    "slotend\0"
    "addc\0"
    "subc\0"
    "memcopy\0"
    "memset\0"
    "asm\0"
    "uavg\0"
    "fp\0"
    "atomic_rmw\0"
    "atomic_cmpxchg\0"
    "vastack\0"
    "vasaved\0"
    "alloca\0"
    "stacksave\0"
    "stackrestore\0"
    "uabd\0"
    "vaccw\0"
    "vmask\0"
    "ehptr\0"
    "ehsel\0"
    "ltc\0"
    "safepoint\0"
    "patchjmp\0"
    "loadtrap\0"
    "storetrap\0"
    "vshuffle\0"
    "vbyteshiftl\0"
    "vbyteshiftr\0"
    "vinsertlane\0"
    "retaddr\0";
static_assert(countStrs(opNames) == (u32)Op::COUNT, "opNames out of sync");

const char* opName(Op o) { return nthStr(opNames, (int)o); }

const char* featureName(u64 bit) {
  switch (bit) {
  case FT_MUL: return "mul";
  case FT_DIV: return "div";
  case FT_ROT32: return "rot32";
  case FT_ROT64: return "rot64";
  case FT_BSWAP: return "bswap";
  case FT_BSWAP_MEM: return "bswap-mem";
  case FT_MISALIGNED: return "misaligned";
  case FT_VEC: return "vec";
  case FT_SELECT: return "select";
  case FT_FSQRT: return "fsqrt";
  case FT_FMA: return "fma";
  case FT_FMINMAX: return "fminmax";
  case FT_FMOVE: return "fmove";
  case FT_CMP32: return "cmp32";
  case FT_INDEXED: return "indexed";
  case FT_CLOOP: return "cloop";
  case FT_PREFETCH: return "prefetch";
  case FT_PREFETCH_OP: return "prefetch-op";
  case FT_CLZ: return "clz";
  case FT_DIV32: return "div32";
  case FT_FROUND: return "fround";
  case FT_F16: return "f16";
  case FT_F16CVT: return "f16cvt";
  case FT_MADD: return "madd";
  case FT_CARRY: return "carry";
  case FT_MULSTEP: return "mulstep";
  case FT_MULDIV64: return "muldiv64";
  case FT_FMAF: return "fmaf";
  case FT_FCVT64: return "fcvt64";
  case FT_UADDSAT: return "uaddsat";
  case FT_ABS: return "abs";
  case FT_MINMAX: return "minmax";
  case FT_FDIV: return "fdiv";
  case FT_REM: return "rem";
  case FT_CRC32C: return "crc32c";
  case FT_CRC32: return "crc32";
  case FT_CTZ: return "ctz";
  case FT_POPCNT: return "popcnt";
  case FT_BITREV: return "bitrev";
  case FT_CLMUL: return "clmul";
  case FT_MULHS: return "mulhs";
  case FT_FSELECT: return "fselect";
  case FT_REP_MEM: return "rep-mem";
  case FT_ERMS: return "erms";
  case FT_FSRM: return "fsrm";
  case FT_ANDN: return "andn";
  case FT_FIELD: return "field";
  case FT_CARRY_SIGN: return "carry-sign";
  case FT_COUNT32: return "count32";
  case FT_CLZNZ: return "clznz";
  case FT_ZBYTES: return "zbytes";
  case FT_UITOF: return "uitof";
  case FT_UFTOI: return "uftoi";
  case FT_FRINT: return "frint";
  default: return "?";
  }
}

// whether x's arithmetic may contain the address of a slot or global: a walk
// over operands with a visited set (phis form cycles), within a budget;
// loads, arguments and calls (addresses that escaped already) only if any
static bool hasAddress(Inst* x, bool any = false) {
  auto leaf = [any](Inst* v) -> int {
    if (v->op == Op::Slot || v->op == Op::Global)
      return 1;
    if (v->op == Op::Load || v->op == Op::Arg || isVaArea(v->op) || v->op == Op::CallRes || isCall(v->op))
      return any;
    return v->op == Op::Const || v->op == Op::Func ? 0 : -1;
  };
  if (int l = leaf(x); l >= 0)
    return l;
  const u32 BUDGET = 256;
  const u32 HT_SIZE = 512;
  static thread_local Inst* ht[HT_SIZE];
  static thread_local u16 used[BUDGET];
  static thread_local Inst* work[BUDGET];
  u32 nused = 0, nwork = 0;
  auto clear = [&]() {
    for (u32 i = 0; i < nused; i++)
      ht[used[i]] = nullptr;
  };
  auto visit = [&](Inst* v) -> int {
    if (int l = leaf(v); l >= 0)
      return l;
    u32 h = (u32)(((uintptr_t)v >> 4) * 2654435761u) & (HT_SIZE - 1);
    while (ht[h]) {
      if (ht[h] == v)
        return 0;
      h = (h + 1) & (HT_SIZE - 1);
    }
    if (nused >= BUDGET)
      return 1;
    ht[h] = v;
    used[nused++] = (u16)h;
    work[nwork++] = v;
    return 0;
  };
  if (visit(x)) {
    clear();
    return true;
  }
  while (nwork) {
    Inst* v = work[--nwork];
    for (Inst* a : v->args)
      if (visit(a)) {
        clear();
        return true;
      }
  }
  clear();
  return false;
}

bool addressEscapes(Inst* x, Vec<Inst*>* uses, const IRModule* m) {
  static thread_local Vec<Inst*> work, seen, ht;
  work.clear();
  seen.clear();
  if (ht.n < 64)
    ht.assign(64, nullptr);
  auto insertHt = [&](Inst* v) -> bool {
    if (seen.n * 2 >= ht.n) {
      u32 ncap = ht.n * 2;
      ht.assign(ncap, nullptr);
      u32 mask = ncap - 1;
      for (Inst* s : seen) {
        u32 h = (u32)(((uintptr_t)s >> 4) * 2654435761u) & mask;
        while (ht[h])
          h = (h + 1) & mask;
        ht[h] = s;
      }
    }
    u32 mask = ht.n - 1;
    u32 h = (u32)(((uintptr_t)v >> 4) * 2654435761u) & mask;
    while (ht[h]) {
      if (ht[h] == v)
        return false;
      h = (h + 1) & mask;
    }
    ht[h] = v;
    seen.push(v);
    return true;
  };
  auto clearHt = [&]() {
    u32 mask = ht.n - 1;
    for (Inst* s : seen) {
      u32 h = (u32)(((uintptr_t)s >> 4) * 2654435761u) & mask;
      while (ht[h] != s)
        h = (h + 1) & mask;
      ht[h] = nullptr;
    }
  };
  auto push = [&](Inst* v) {
    if (insertHt(v))
      work.push(v);
  };
  // Follow each forwarded argument in the same worklist, including recursive calls.
  auto forwarded = [&](Inst* u, Inst* v) {
    if (!m || uses || x->op != Op::Arg)
      return false;
    const IRFunc* g = m->funcs[(u32)u->imm];
    if (g->exported || g->nparams != u->args.n)
      return false;
    for (u32 j = 0; j < u->args.n; j++) {
      if (u->args[j] != v)
        continue;
      if (j < g->noCapture.n && g->noCapture[j]) {
        if (g->noCapture[j] != 1)
          return false;
        continue;
      }
      if (!g->blocks.n)
        return false;
      Inst* arg = nullptr;
      for (Inst* a : g->blocks[0]->insts)
        if (!a->dead && a->op == Op::Arg && a->imm == j) {
          if (arg || a->aux || a->ty != IT_W)
            return false;
          arg = a;
        }
      if (!arg)
        return false;
      push(arg);
    }
    return true;
  };
  push(x);
  bool esc = false;
  auto escape = [&](Inst* u) {
    esc = true;
    if (uses)
      uses->push(u);
    return !uses;
  };
  while (work.n) {
    Inst* v = work.back();
    work.pop();
    for (Inst* u : v->users) {
      switch (u->op) {
      case Op::DbgValue:
      case Op::Safepoint:
      case Op::Prefetch:
      case Op::Eq:
      case Op::Ne:
      case Op::LtS:
      case Op::LeS:
      case Op::LtU:
      case Op::LeU:
        break;
      case Op::MemCopy:
        if ((u->vol || u->args[2] == v) && escape(u)) {
          clearHt();
          return true;
        }
        break;
      case Op::MemSet:
        if ((u->vol || u->args[0] != v || u->args[1] == v || u->args[2] == v) && escape(u)) {
          clearHt();
          return true;
        }
        break;
      // volatile accesses: memory others (devices) may access as well
      case Op::Load:
      case Op::LoadTrap:
      case Op::VLoad:
        if ((u->args[0] != v || u->vol) && escape(u)) {
          clearHt();
          return true;
        }
        break;
      case Op::Store:
      case Op::StoreTrap:
      case Op::VStore:
        if ((u->args[0] != v || u->args[1] == v || u->vol) && escape(u)) {
          clearHt();
          return true;
        }
        break;
      // within the object: plus or minus an integer free of addresses
      // (where addrObject finds the object, else disambiguation could not)
      case Op::Add:
      case Op::Sub: {
        // For arguments, only retention matters, not the base of a derived address.
        if (x->op == Op::Arg) {
          push(u);
          break;
        }
        Inst* other = u->args[0] == v ? u->args[1] : u->args[0];
        if (u->args[0] == u->args[1] || (u->op == Op::Sub && u->args[1] == v) || hasAddress(other) || addrObject(u) != x) {
          if (escape(u)) {
            clearHt();
            return true;
          }
          break;
        }
        push(u);
        break;
      }
      case Op::Phi:
        if (x->op != Op::Arg && addrObject(u) != x) {
          if (escape(u)) {
            clearHt();
            return true;
          }
          break;
        }
        push(u);
        break;
      case Op::Call:
        if (forwarded(u, v))
          break;
        [[fallthrough]];
      default:
        if (escape(u)) {
          clearHt();
          return true;
        }
      }
    }
  }
  clearHt();
  return esc;
}

void escapeAnalysis(IRModule& m, bool program) {
  m.escapes.resize(m.globals.n);
  for (u32 g = 0; g < m.globals.n; g++)
    m.escapes[g] = (!program && m.globals[g].exported) || m.globals[g].section || m.globals[g].undef;
  // an address in data escapes
  for (const Global& g : m.globals)
    for (const GlobalRef& r : g.refs)
      if (!r.func)
        m.escapes[r.index] = 1;
  for (IRFunc* f : m.funcs)
    for (Block* b : f->blocks)
      for (Inst* i : b->insts)
        if (!i->dead && i->op == Op::Global && !m.escapes[(u32)i->imm] && addressEscapes(i))
          m.escapes[(u32)i->imm] = 1;
}

static Inst* const ADDR_SELF = (Inst*)(uintptr_t)1;
static constexpr u32 ADDR_DEPTH = 16;

// params: pointer parameters are objects as well; an address that several of
// them make up (q + (p - q)) ends the budget, its object is unknown
RIVR_NOINLINE static Inst* addrObjectRec(Inst* a, u32 d, u32& budget, Inst** seen, u32& nseen, bool params) {
  auto other = [&](Inst* x, u32 depth) {
    Inst* r = addrObjectRec(x, depth + 1, budget, seen, nseen, true);
    return r && r != ADDR_SELF;
  };
  for (; d < ADDR_DEPTH && budget; d++) {
    budget--;
    if (a->op == Op::Slot || a->op == Op::Global || (params && a->op == Op::Arg && a->tc))
      return a;
    if (a->op == Op::Phi) {
      if (!a->args.n)
        return nullptr;
      for (u32 k = 0; k < nseen; k++)
        if (seen[k] == a)
          return ADDR_SELF;
      seen[nseen++] = a;
      Inst* obj = nullptr;
      bool ok = true;
      for (Inst* arg : a->args) {
        Inst* r = addrObjectRec(arg, d + 1, budget, seen, nseen, params);
        if (!r) {
          ok = false;
          if (params)
            continue;
          break;
        }
        if (r == ADDR_SELF)
          continue;
        if (obj && (obj->op != r->op || obj->imm != r->imm)) {
          ok = false;
          break;
        }
        obj = r;
      }
      if (params && !ok && obj)
        budget = 0;
      nseen--;
      if (!ok)
        return nullptr;
      return obj ? obj : nseen ? ADDR_SELF
                               : nullptr;
    }
    // pointer minus integer (not pointer minus pointer)
    if (a->op == Op::Sub) {
      if (hasAddress(a->args[1], true) || (params && other(a->args[1], d))) {
        budget = params ? 0 : budget;
        return nullptr;
      }
      a = a->args[0];
      continue;
    }
    if (a->op != Op::Add || a->args[0] == a->args[1]) {
      if (params && a->op != Op::Load && isPure(a->op))
        for (Inst* x : a->args)
          if (other(x, d))
            budget = 0;
      return nullptr;
    }
    if (a->args[1]->op == Op::Const) {
      a = a->args[0];
      continue;
    }
    if (a->args[0]->op == Op::Const) {
      a = a->args[1];
      continue;
    }
    // pointer plus integer: at most one operand carries an address; in a sum
    // of integers the other one may be the distance to another object
    Inst* l = addrObjectRec(a->args[0], d + 1, budget, seen, nseen, params);
    Inst* r = addrObjectRec(a->args[1], d + 1, budget, seen, nseen, params);
    if ((l && r) || (!a->ptr && (l || r) && hasAddress(a->args[l ? 1 : 0], true))) {
      budget = params ? 0 : budget;
      return nullptr;
    }
    return l ? l : r;
  }
  budget = params ? 0 : budget;
  return nullptr;
}

Inst* addrObject(Inst* a) {
  Op op = a->op;
  if (op == Op::Slot || op == Op::Global)
    return a;
  if (op == Op::Add && a->args[1]->op == Op::Const &&
      (a->args[0]->op == Op::Slot || a->args[0]->op == Op::Global))
    return a->args[0];
  if (op != Op::Add && op != Op::Sub && op != Op::Phi)
    return nullptr;
  u32 budget = 64, nseen = 0;
  Inst* seen[ADDR_DEPTH];
  Inst* r = addrObjectRec(a, 0, budget, seen, nseen, false);
  return r == ADDR_SELF ? nullptr : r;
}

bool restrictApart(const IRModule& m, Inst* a, Inst* b) {
  if (!m.restricts)
    return false;
  auto root = [](Inst* x) -> Inst* {
    u32 budget = 64, nseen = 0;
    Inst* seen[ADDR_DEPTH];
    Inst* r = addrObjectRec(x, 0, budget, seen, nseen, true);
    return r == ADDR_SELF || !budget ? nullptr : r;
  };
  auto restr = [](Inst* x) { return x->op == Op::Arg && x->tc == 2; };
  Inst *x = root(a), *y = x ? root(b) : nullptr;
  return y && (restr(x) || restr(y)) && (x->op != y->op || x->imm != y->imm);
}

Inst* addrBase(Inst* a, i64& off) {
  off = 0;
  while (a->op == Op::Add && a->args[1]->op == Op::Const) {
    i64 next;
    if (__builtin_add_overflow(off, a->args[1]->imm, &next))
      break;
    off = next;
    a = a->args[0];
  }
  return a;
}

bool readOnlyObject(const IRModule& m, Inst* obj) {
  if (!obj || obj->op != Op::Global)
    return false;
  u8 s = m.globals[(u32)obj->imm].sect;
  return s == Global::RODATA || s == Global::RELRO;
}

thread_local u64 irEpoch = 1;
thread_local u64 memEpoch = 1;
static thread_local u64 dbgEpoch = 1;

// a debug marker's operands are no part of the code: analyses cached by
// irEpoch stay valid when they change (-g must not change the code); only
// irCleanup, which removes dead markers, goes by dbgEpoch too
static void bump(Inst* i) {
  i->touched = true;
  if (i->op == Op::DbgValue)
    dbgEpoch++;
  else
    irEpoch++;
}

bool machConst(const Inst* i, i64& v) {
  i64 b;
  switch (i->op) {
  case Op::Const: v = i->imm; return true;
  case Op::SExt:
  case Op::ZExt: {
    if (!machConst(i->args[0], v))
      return false;
    const u32 b = (u32)i->imm;
    if (b > 0 && b < 64) {
      const u64 mask = (1ull << b) - 1;
      v = (i64)((u64)v & mask);
      if (i->op == Op::SExt && ((u64)v & (1ull << (b - 1))))
        v |= ~(i64)mask;
    }
    return true;
  }
  case Op::Or:
  case Op::Shl:
    if (!machConst(i->args[0], v) || !machConst(i->args[1], b))
      return false;
    v = i->op == Op::Or ? v | b : (i64)((u64)v << (b & 63));
    return true;
  default: return false;
  }
}

void addArg(Inst* i, Inst* a) {
  bump(i);
  if (isMemOrAddrOp(i->op) || isMemOrAddrOp(a->op))
    memEpoch++;
  if (__builtin_expect(i->args.n < i->args.cap, 1))
    i->args.p[i->args.n++] = a;
  else
    i->args.push(a);
  if (__builtin_expect(a->users.n < a->users.cap, 1))
    a->users.p[a->users.n++] = i;
  else
    a->users.push(i);
}

const Loc IRFunc::zeroLoc = {};

Inst* IRFunc::newInst(Op op, u8 ty, Block* bb, const Loc& loc) {
  Inst* i = A.make<Inst>();
  i->op = op;
  i->ty = ty;
  i->id = nextId++;
  realIds += op != Op::DbgValue;
  writerGen += isMemEffect(op) || op == Op::Slot || op == Op::Global ||
               op == Op::Alloca || op == Op::StackSave || op == Op::StackRestore;
  i->bb = bb;
  i->loc = loc;
  if (op == Op::LoadTrap || op == Op::StoreTrap)
    hasTraps = true;
  return i;
}

Inst* IRFunc::newInst(Op op, u8 ty, Block* bb, const Loc& loc, Inst* a) {
  Inst* i = newInst(op, ty, bb, loc);
  if (a)
    addArg(i, a);
  return i;
}

Inst* IRFunc::newInst(Op op, u8 ty, Block* bb, const Loc& loc, Inst* a, Inst* b) {
  Inst* i = newInst(op, ty, bb, loc, a);
  if (b)
    addArg(i, b);
  return i;
}

Inst* IRFunc::newInst(Op op, u8 ty, Block* bb, const Loc& loc, Inst* a, Inst* b, Inst* c) {
  Inst* i = newInst(op, ty, bb, loc, a, b);
  if (c)
    addArg(i, c);
  return i;
}

Inst* IRFunc::newConst(i64 v, u8 ty, Block* bb, const Loc& loc) {
  Inst* k = newInst(Op::Const, ty, bb, loc);
  k->imm = v;
  return k;
}

Inst* IRFunc::emitAt(Block* bb, u32 pos, Op op, u8 ty, const Loc& loc) {
  Inst* i = newInst(op, ty, bb, loc);
  bb->insts.insert(pos, i);
  return i;
}

Inst* IRFunc::emitAt(Block* bb, u32 pos, Op op, u8 ty, const Loc& loc, Inst* a) {
  Inst* i = newInst(op, ty, bb, loc, a);
  bb->insts.insert(pos, i);
  return i;
}

Inst* IRFunc::emitAt(Block* bb, u32 pos, Op op, u8 ty, const Loc& loc, Inst* a, Inst* b) {
  Inst* i = newInst(op, ty, bb, loc, a, b);
  bb->insts.insert(pos, i);
  return i;
}

Inst* IRFunc::emitAt(Block* bb, u32 pos, Op op, u8 ty, const Loc& loc, Inst* a, Inst* b, Inst* c) {
  Inst* i = newInst(op, ty, bb, loc, a, b, c);
  bb->insts.insert(pos, i);
  return i;
}

Inst* IRFunc::emitEnd(Block* bb, Op op, u8 ty, const Loc& loc) {
  Inst* i = newInst(op, ty, bb, loc);
  if (__builtin_expect(bb->insts.n < bb->insts.cap, 1))
    bb->insts.p[bb->insts.n++] = i;
  else
    bb->insts.push(i);
  return i;
}

Inst* IRFunc::emitEnd(Block* bb, Op op, u8 ty, const Loc& loc, Inst* a) {
  Inst* i = newInst(op, ty, bb, loc, a);
  if (__builtin_expect(bb->insts.n < bb->insts.cap, 1))
    bb->insts.p[bb->insts.n++] = i;
  else
    bb->insts.push(i);
  return i;
}

Inst* IRFunc::emitEnd(Block* bb, Op op, u8 ty, const Loc& loc, Inst* a, Inst* b) {
  Inst* i = newInst(op, ty, bb, loc, a, b);
  if (__builtin_expect(bb->insts.n < bb->insts.cap, 1))
    bb->insts.p[bb->insts.n++] = i;
  else
    bb->insts.push(i);
  return i;
}

Inst* IRFunc::emitEnd(Block* bb, Op op, u8 ty, const Loc& loc, Inst* a, Inst* b, Inst* c) {
  Inst* i = newInst(op, ty, bb, loc, a, b, c);
  if (__builtin_expect(bb->insts.n < bb->insts.cap, 1))
    bb->insts.p[bb->insts.n++] = i;
  else
    bb->insts.push(i);
  return i;
}

Inst* IRFunc::emitConstAt(Block* bb, u32 pos, i64 v, u8 ty, const Loc& loc) {
  Inst* k = newConst(v, ty, bb, loc);
  bb->insts.insert(pos, k);
  return k;
}

Inst* IRFunc::emitConstEnd(Block* bb, i64 v, u8 ty, const Loc& loc) {
  Inst* k = newConst(v, ty, bb, loc);
  bb->insts.push(k);
  return k;
}

Block* IRFunc::newBlock(const Block* like, bool sealed, bool push) {
  Block* b = A.make<Block>();
  if (like) {
    b->ehPadIdx = like->ehPadIdx;
    b->ehAction = like->ehAction;
    b->rare = like->rare;
  }
  b->sealed = sealed;
  b->reachable = sealed;
  if (push) {
    b->id = blocks.n;
    blocks.push(b);
  }
  return b;
}

// Places in the long user lists that removeUser() had to search often: a hint by hash of value and user,
// checked against the list, as others change that too
struct UserPlaces {
  struct Entry {
    u32 key, at;
  };
  static constexpr u32 NONE = ~0u, TWICE = ~0u - 1;
  Vec<Entry> tab;
  u32 used = 0, listed = 0;  // listed: the users of all indexed lists

  static u64 hash(const Inst* v, const Inst* u) {
    u64 h = ((u64)(uintptr_t)v * 0x9E3779B97F4A7C15ull ^ (u64)(uintptr_t)u) * 0xC2B2AE3D27D4EB4Full;
    return h ^ h >> 29;
  }
  Entry* find(u64 h) {
    u32 key = (u32)(h >> 32) | 1, mask = tab.n - 1;
    for (u32 k = (u32)h & mask;; k = (k + 1) & mask)
      if (!tab[k].key || tab[k].key == key)
        return &tab[k];
  }
  // for n more; a full table starts again empty, with space for the lists it had
  void room(u32 n) {
    if (((u64)used + n) * 2 <= tab.n)
      return;
    u64 need = ((u64)listed + n) * 4;
    u32 m = tab.n ? tab.n : 1024;
    while (m < need)
      m *= 2;
    tab.assign(m, Entry{0, 0});
    used = listed = 0;
  }
  Entry& add(u64 h) {
    Entry* e = find(h);
    if (!e->key) {
      *e = Entry{(u32)(h >> 32) | 1, NONE};
      used++;
    }
    return *e;
  }
  void index(Inst* v) {
    Inst** up = v->users.p;
    u32 n = v->users.n;
    room(n + 2);
    Entry& size = add(~hash(v, nullptr));
    listed += n - (size.at == NONE ? 0 : size.at);
    size.at = n;
    for (u32 k = 0; k < n; k++)
      add(hash(v, up[k])).at = NONE;
    for (u32 k = 0; k < n; k++) {
      Entry& e = add(hash(v, up[k]));
      e.at = e.at == NONE ? k : TWICE;
    }
  }
  void reset() {
    tab.reset();
    used = listed = 0;
  }
};
static thread_local UserPlaces userPlaces;
void irResetUserPlaces() { userPlaces.reset(); }

// user's last place in v's users, ~0u for none
static u32 lastPlace(Inst* v, Inst* user) {
  Inst** up = v->users.p;
  u32 n = v->users.n, k = n;
  auto search = [&] {
    while (k-- > 0)
      if (up[k] == user)
        return k;
    return ~0u;
  };
  if (n < 256)
    return search();
  UserPlaces& P = userPlaces;
  if (P.tab.n) {
    UserPlaces::Entry* e = P.find(P.hash(v, user));
    if (e->key && e->at < n && up[e->at] == user) {
      u32 uses = 0;
      for (Inst* a : user->args)
        uses += a == v;
      if (uses == 1)
        return e->at;
    }
  }
  u32 at = search();
  // its steps since the last index pay for the next one
  P.room(1);
  UserPlaces::Entry& w = P.add(P.hash(v, nullptr));
  u32 steps = (w.at == UserPlaces::NONE ? 0 : w.at) + (at == ~0u ? n : n - at) / 64;
  if (steps < n / 8)
    w.at = steps;
  else {
    w.at = 0;
    P.index(v);
  }
  return at;
}

RIVR_NOINLINE void removeUser(Inst* v, Inst* user) {
  bump(user);
  if (isMemOrAddrOp(user->op) || isMemOrAddrOp(v->op))
    memEpoch++;
  // rules of a value with few users (a debug marker is none)
  if (user->op != Op::DbgValue && irRealUsers(v, 5) <= 4)
    for (Inst* u : v->users)
      u->touched = true;
  Inst** up = v->users.p;
  u32 n = v->users.n;
  if (n == 1) {
    if (up[0] == user)
      v->users.n = 0;
    return;
  }
  u32 k = lastPlace(v, user);
  if (k == ~0u)
    return;
  if (user->op == Op::DbgValue) {
    v->users.erase(k);
    return;
  }
  // swap with the last non-DbgValue user so -g never changes user order
  u32 last = n;
  while (last > k + 1 && up[last - 1]->op == Op::DbgValue)
    last--;
  up[k] = up[last - 1];
  if (n >= 256 && userPlaces.tab.n) {
    UserPlaces::Entry* e = userPlaces.find(UserPlaces::hash(v, up[k]));
    if (e->key && e->at == last - 1)
      e->at = k;
  }
  if (last == n)
    v->users.n = n - 1;
  else
    v->users.erase(last - 1);
}

// removes v's users that are gone in one pass (removeUser of each is quadratic for
// many), the others keep their order
template <class F>
static void removeUsers(Inst* v, F gone) {
  u32 w = 0;
  for (Inst* u : v->users) {
    if (!gone(u)) {
      v->users[w++] = u;
      continue;
    }
    bump(u);
    if (isMemOrAddrOp(u->op) || isMemOrAddrOp(v->op))
      memEpoch++;
  }
  v->users.n = w;
}
void removeDeadUsers(Inst* v) {
  removeUsers(v, [](Inst* u) { return u->dead; });
}
void removeFormerUsers(Inst* v) {
  removeUsers(v, [&](Inst* u) {
    for (Inst* a : u->args)
      if (a == v)
        return false;
    return true;
  });
  if (irRealUsers(v, 4) <= 3)  // (as removeUser)
    for (Inst* u : v->users)
      u->touched = true;
}

void replaceAllUses(Inst* old, Inst* nw) {
  if (old == nw)
    return;
  irEpoch++;
  u32 nu = old->users.n;
  bool mem = isMemOrAddrOp(old->op) || isMemOrAddrOp(nw->op);
  if (!nu) {
    if (mem)
      memEpoch++;
    return;
  }
  nw->users.reserve(nw->users.n + nu);
  Inst** up = old->users.p;
  Inst* prev = nullptr;
  static thread_local Vec<Inst*> repHt;
  static thread_local Vec<u32> repUsed;
  bool useHt = nu >= 8;
  u32 mask = 0;
  if (useHt) {
    u32 need = 64;
    while (need < nu * 2)
      need *= 2;
    if (repHt.n < need)
      repHt.assign(need, nullptr);
    mask = repHt.n - 1;
    repUsed.clear();
  }
  Inst** ht = repHt.p;
  for (u32 k = 0; k < nu; k++) {
    Inst* u = up[k];
    if (u == prev)
      continue;
    prev = u;
    if (useHt) {
      u32 h = (u32)(((uintptr_t)u >> 4) * 2654435761u) & mask;
      bool dup = false;
      while (ht[h]) {
        if (ht[h] == u) {
          dup = true;
          break;
        }
        h = (h + 1) & mask;
      }
      if (dup)
        continue;
      ht[h] = u;
      repUsed.push(h);
    }
    if (!mem && isMemOrAddrOp(u->op))
      mem = true;
    u->touched = true;
    Inst** ap = u->args.p;
    u32 na = u->args.n;
    for (u32 j = 0; j < na; j++)
      if (ap[j] == old) {
        ap[j] = nw;
        if (nw->users.n < nw->users.cap)
          nw->users.p[nw->users.n++] = u;
        else
          nw->users.push(u);
      }
  }
  if (useHt) {
    for (u32 s : repUsed)
      ht[s] = nullptr;
    if (repHt.cap > 16384)
      repHt.reset();
    if (repUsed.cap > 8192)
      repUsed.reset();
  }
  if (mem)
    memEpoch++;
  old->users.n = 0;
}

void irRewriteUsers(Inst* from, Inst* to, const Vec<Inst*>& users) {
  if (from == to || !users.n)
    return;
  irEpoch++;
  bool mem = isMemOrAddrOp(from->op) || isMemOrAddrOp(to->op);
  for (Inst* u : users) {
    mem |= isMemOrAddrOp(u->op);
    u->touched = true;
    for (Inst*& a : u->args)
      if (a == from) {
        a = to;
        to->users.push(u);
      }
  }
  u32 w = 0;
  for (u32 q = 0; q < from->users.n; q++) {
    Inst* u = from->users[q];
    bool keep = false;
    for (Inst* a : u->args)
      if (a == from) {
        keep = true;
        break;
      }
    if (keep)
      from->users[w++] = u;
  }
  from->users.n = w;
  if (mem)
    memEpoch++;
}

Inst* irEmitBr(IRFunc* f, Block* from, Block* to, const Loc& loc) {
  Inst* x = f->emitEnd(from, Op::Br, IT_VOID, loc);
  x->tgt[0] = to;
  irAddEdge(from, to);
  return x;
}

Inst* irEmitPatchJmp(IRFunc* f, Block* from, Block* fallback, u32 tag, const Loc& loc) {
  Inst* x = f->emitEnd(from, Op::PatchJmp, IT_VOID, loc);
  x->tgt[0] = fallback;
  x->aux = tag;
  irAddEdge(from, fallback);
  return x;
}

Inst* irEmitCondBr(IRFunc* f, Block* from, Inst* cond, Block* t, Block* e, const Loc& loc) {
  Inst* x = f->emitEnd(from, Op::CondBr, IT_VOID, loc, cond);
  x->tgt[0] = t;
  x->tgt[1] = e;
  irAddEdge(from, t);
  irAddEdge(from, e);
  return x;
}

Block* irBlockAfter(IRFunc* f, Block* after, const Block* like) {
  Block* b = f->newBlock(like ? like : after, true, false);
  u32 at = 0;
  while (at < f->blocks.n && f->blocks[at] != after)
    at++;
  f->blocks.insert(at < f->blocks.n ? at + 1 : f->blocks.n, b);
  b->id = f->blocks.n - 1;
  f->cfgEpoch++;
  return b;
}

void dropArgs(Inst* u) {
  for (Inst* a : u->args)
    removeUser(a, u);
  u->args.clear();
}

void passMarkers(IRFunc* f, Block* X, Block* S, bool end) {
  u32 at = end && S->term() ? S->insts.n - 1 : end ? S->insts.n
                                                   : 0;
  while (!end && at < S->insts.n && (S->insts[at]->dead || S->insts[at]->op == Op::Phi))
    at++;
  // one per variable: those lost already in the markers next to the place
  Vec<u8> seen;
  seen.resize(f->dbgVars.n);
  for (u32 k = at; end ? k > 0 : k < S->insts.n; k += end ? -1u : 1u) {
    Inst* m = S->insts[end ? k - 1 : k];
    if (m->dead)
      continue;
    if (m->op != Op::DbgValue)
      break;
    u8& v = seen[(u32)m->imm];
    if (!m->args.n)
      v |= !end || !v;
    if (end)
      v |= 2;
  }
  for (u32 k = 0; k < X->insts.n; k++) {
    Inst* i = X->insts[k];
    if (i->op != Op::DbgValue || i->dead || (seen[(u32)i->imm] & 1))
      continue;
    seen[(u32)i->imm] = 1;
    f->emitAt(S, at++, Op::DbgValue, IT_VOID, i->loc)->imm = i->imm;
  }
}

void dropMarkers(IRFunc* f, Inst* x, u32 bits, Vec<u8>& seen) {
  Vec<Inst*> work;
  if (seen.n < f->nextId)
    seen.resize(f->nextId);
  for (;;) {
    for (u32 k = x->users.n; k-- > 0;) {
      Inst* u = x->users[k];
      if (u->op == Op::DbgValue && !u->dead && (!u->size || u->size * 8u > bits))
        dropArgs(u);
      else if (!u->dead && u->lowBits && u->id < seen.n && !seen[u->id]) {
        seen[u->id] = 1;
        work.push(u);
      }
    }
    if (!work.n)
      return;
    x = work.back();
    work.pop();
    bits = x->lowBits;
  }
}

void releaseBody(IRFunc* f) {
  f->blocks.reset();
  f->slots.reset();
  f->rpo.reset();
  f->domOrder.reset();
  f->domIdom.reset();
  f->blockWeights.reset();
  f->edgeWeights.reset();
  f->A.reset();
}

bool hasRealUser(const Inst* i) {
  for (const Inst* u : i->users)
    if (!u->dead && u->op != Op::DbgValue)
      return true;
  return false;
}

Inst* irSoleUser(const Inst* i) {
  Inst* x = nullptr;
  for (Inst* u : i->users) {
    if (u->dead || u->op == Op::DbgValue)
      continue;
    if (x)
      return nullptr;
    x = u;
  }
  return x;
}

u32 irRealUsers(const Inst* i, u32 limit) {
  u32 n = 0;
  for (const Inst* u : i->users) {
    n += !u->dead && u->op != Op::DbgValue;
    if (n >= limit)
      return n;
  }
  return n;
}

void irCopyMeta(Inst* dst, const Inst* src) {
  dst->size = src->size;
  dst->sign = src->sign;
  dst->vol = src->vol;
  dst->ptr = src->ptr;
  dst->noOvf = src->noOvf;
  dst->guess = src->guess;
  dst->tc = src->tc;
  dst->aux = src->aux;
}

u32 knownLanes(const Inst* vl) {
  if (vl->op == Op::VLen)
    return vl->aux && vl->args[0]->op == Op::Const ? (u32)vl->args[0]->imm : 0;
  return vl->op == Op::Const && vl->imm > 0 && vl->imm <= 64 ? (u32)vl->imm : 0;
}

u32 irAccessBytes(const Inst* i) {
  if (i->op == Op::Load || i->op == Op::Store)
    return i->size;
  bool ld = i->op == Op::VLoad;
  if ((ld || i->op == Op::VStore) && !i->imm && (i->aux == 0 || i->aux == 2) && i->args.n >= (ld ? 2 : 3))
    return knownLanes(i->args[ld ? 1 : 2]) * (i->size ? i->size : laneBytes(ld ? i->ty : i->args[1]->ty));
  return 0;
}

static bool isPtrRoot(Inst* p) {
  return p->op == Op::Slot || p->op == Op::Global || p->op == Op::Arg;
}

static bool boundedIndexMax(Inst* idx, u64& maxBytes) {
  u32 sh = 0;
  if (idx->op == Op::Shl && idx->args[1]->op == Op::Const && idx->args[1]->imm >= 0 && idx->args[1]->imm <= 8) {
    sh = (u32)idx->args[1]->imm;
    idx = idx->args[0];
  }
  u64 limit = ~0ull;
  if (idx->op == Op::ZExt && idx->imm > 0 && idx->imm < 64) {
    limit = (1ull << (u32)idx->imm) - 1;
    idx = idx->args[0];
  }
  if (idx->op == Op::And && idx->args[1]->op == Op::Const && idx->args[1]->imm > 0) {
    u64 c = (u64)idx->args[1]->imm & limit;
    if (c > 0 && c < (1ull << (31 - sh))) {
      maxBytes = c << sh;
      return true;
    }
  }
  if (idx->op == Op::Load && !idx->sign && idx->size && idx->size <= 2) {
    u64 lmax = (1ull << (idx->size * 8u)) - 1;
    if (lmax < limit)
      limit = lmax;
  }
  if (limit <= 0xffffu) {
    maxBytes = limit << sh;
    return true;
  }
  return false;
}

bool addrRange(Inst* a, u32 sz, Inst*& base, i64& lo, i64& hi) {
  if (!sz)
    return false;
  i64 off = 0, span = (i64)sz;
  for (u32 depth = 0; depth < 8; depth++) {
    i64 d = 0;
    a = addrBase(a, d);
    if (__builtin_add_overflow(off, d, &off))
      return false;
    if (a->op == Op::Add && a->ptr && a->aux && a->args.n == 2) {
      i64 end = 0;
      if (off < 0 || __builtin_add_overflow(off, span, &end) || end > (i64)a->aux)
        return false;
      Inst *x = a->args[0], *y = a->args[1];
      i64 dx = 0, dy = 0;
      Inst *bx = addrBase(x, dx), *by = addrBase(y, dy);
      bool rx = isPtrRoot(bx), ry = isPtrRoot(by);
      if (rx && !ry && !addrObject(y)) {
        if (__builtin_add_overflow(dx, off, &lo) || __builtin_add_overflow(lo, (i64)a->aux, &hi))
          return false;
        base = bx;
        return true;
      }
      if (ry && !rx && !addrObject(x)) {
        if (__builtin_add_overflow(dy, off, &lo) || __builtin_add_overflow(lo, (i64)a->aux, &hi))
          return false;
        base = by;
        return true;
      }
      if (bx->op == Op::Add && bx->ptr && bx->aux && !ry && !addrObject(y)) {
        if (__builtin_add_overflow(off, dx, &off))
          return false;
        a = bx;
        continue;
      }
      if (by->op == Op::Add && by->ptr && by->aux && !rx && !addrObject(x)) {
        if (__builtin_add_overflow(off, dy, &off))
          return false;
        a = by;
        continue;
      }
      return false;
    }
    if (a->op == Op::Add && a->args.n == 2 && span <= (1ll << 30)) {
      Inst *x = a->args[0], *y = a->args[1];
      u64 maxB = 0;
      auto tryMask = [&](Inst* ptr, Inst* idx) -> bool {
        if (addrObject(idx) || !boundedIndexMax(idx, maxB))
          return false;
        i64 dp = 0;
        Inst* bp = addrBase(ptr, dp);
        i64 nlo, total = span + (i64)maxB, nhi;
        if (total >= (1ll << 31) || __builtin_add_overflow(dp, off, &nlo) || __builtin_add_overflow(nlo, total, &nhi))
          return false;
        if (isPtrRoot(bp) || bp->op == Op::Load) {
          base = bp;
          lo = nlo;
          hi = nhi;
          return true;
        }
        if (bp->op == Op::Add) {
          off = nlo;
          span = total;
          a = bp;
          return false;
        }
        return false;
      };
      Inst* prev = a;
      if (tryMask(x, y))
        return true;
      if (a != prev)
        continue;
      if (tryMask(y, x))
        return true;
      if (a != prev)
        continue;
    }
    base = a;
    lo = off;
    if (__builtin_add_overflow(off, span, &hi))
      return false;
    return true;
  }
  return false;
}
bool mayAliasImpl(const IRModule& M, Inst* s, u32 n, Inst* l, u32 m, bool (*priv)(Inst*, void*), void* ctx, u8 cs, u8 cl) {
  Inst *os = addrObject(s), *ol = addrObject(l);
  if (readOnlyObject(M, ol))
    return false;
  if (distinctObjects(os, ol))
    return false;
  if ((!os && ol && priv(ol, ctx)) || (!ol && os && priv(os, ctx)))
    return false;
  i64 ds, dl;
  Inst *bs = addrBase(s, ds), *bl = addrBase(l, dl);
  if (sameObject(bs, bl))
    return constOffsetsOverlap(M, ds, n, dl, m);
  Inst *rs, *rl;
  i64 loS, hiS, loL, hiL;
  if (addrRange(s, n, rs, loS, hiS) && addrRange(l, m, rl, loL, hiL) && sameObject(rs, rl))
    return constOffsetsOverlap(M, loS, (u32)(hiS - loS), loL, (u32)(hiL - loL));
  return classesAlias(M, cs, cl) && !restrictApart(M, s, l);
}

Block* splitEdges(IRModule& M, IRFunc* f, Block* b, const Vec<u32>& ks, Block* after, const Loc& loc) {
  f->cfgEpoch++;
  Block* d = f->newBlock(b->preds[ks[0]], true, false);
  d->id = f->blocks.n;
  u32 at = f->blocks.n;
  while (after && at > 0 && f->blocks[at - 1] != after)
    at--;
  f->blocks.insert(at, d);
  auto make = [&](Op op, u8 ty, Loc l) { return f->emitEnd(d, op, ty, l); };
  for (Inst* x : b->insts) {
    if (x->dead || x->op != Op::Phi)
      continue;
    Inst* v = x->args[ks[0]];
    bool same = true;
    for (u32 k : ks)
      same &= x->args[k] == v;
    if (!same) {
      v = make(Op::Phi, x->ty, x->loc);
      for (u32 k : ks)
        addArg(v, x->args[k]);
    }
    for (u32 j = ks.n; j-- > 0;)
      removeUser(x->args[ks[j]], x);
    for (u32 j = ks.n; j-- > 1;)
      x->args.erase(ks[j]);
    x->args[ks[0]] = v;
    v->users.push(x);
  }
  make(Op::Br, IT_VOID, loc)->tgt[0] = b;
  for (u32 k : ks) {
    Block* p = b->preds[k];
    Inst* t = p->term();
    if (hasTgt(t->op))
      for (u32 q = 0; q < countof(t->tgt); q++)
        if (t->tgt[q] == b) {
          t->tgt[q] = d;
          break;
        }
    for (Block*& s : p->succs)
      if (s == b) {
        s = d;
        break;
      }
    d->preds.push(p);
  }
  for (u32 j = ks.n; j-- > 1;)
    b->preds.erase(ks[j]);
  b->preds[ks[0]] = d;
  d->succs.push(b);
  return d;
}

static void removePred(Block* s, Block* p) {
  for (u32 k = s->preds.n; k-- > 0;) {
    if (s->preds[k] != p)
      continue;
    s->preds.erase(k);
    for (Inst* i : s->insts) {
      if (i->op != Op::Phi || i->dead)
        continue;
      removeUser(i->args[k], i);
      i->args.erase(k);
    }
  }
}

// a marker of the dead value i takes the narrow value it extended
static bool markOperand(Inst* u, Inst* i) {
  if (u->args.n != 1 || !i->args.n || !keepsBits(i, u->size * 8) || i->args[0]->dead)
    return false;
  u->args[0] = i->args[0];
  bump(u);
  i->args[0]->users.push(u);
  return true;
}

void killInst(Inst* i) {
  bump(i);
  if (isMemOrAddrOp(i->op))
    memEpoch++;
  // its debug markers lose their value (as irCleanup's of a value it finds dead)
  for (Inst* u : i->users)
    if (u->op == Op::DbgValue && !u->dead && !markOperand(u, i)) {
      for (Inst* a : u->args)
        if (a != i)
          removeUser(a, u);
      u->args.clear();
    }
  dropArgs(i);
  i->dead = true;
}

Inst* Rewriter::mk(Op op, u8 ty, Inst* a, Inst* b) {
  Inst* i = f->newInst(op, ty, cur, loc, a, b);
  out.push(i);
  return i;
}

Inst* Rewriter::konst(u8 ty, i64 v) {
  Inst* c = mk(Op::Const, ty);
  c->imm = canonTy(v, ty, M.wordBits);
  return c;
}

Inst* Rewriter::call(const char* name, u8 ty, Inst* a, Inst* b, Inst* c) {
  Inst* r = mk(Op::Call, ty, a, b);
  if (c)
    addArg(r, c);
  r->imm = helperFunc(M, name);
  return r;
}

void Rewriter::place() {
  cur->insts.clear();
  for (Inst* i : out) {
    i->bb = cur;
    cur->insts.push(i);
  }
}

void Rewriter::sweep() {
  if (!dead.n)
    return;
  for (Inst* i : dead)
    i->dead = true;
  Vec<u8> done;
  done.resize(f->nextId);
  for (Inst* i : dead) {
    for (Inst* a : i->args)
      if (!done[a->id]) {
        done[a->id] = 1;
        removeDeadUsers(a);
      }
    i->args.clear();
    irEpoch++;
  }
  dead.clear();
}

// Block::reachable from the entry; returns count of reachable blocks
u32 markReachable(IRFunc* f) {
  u32 nb = f->blocks.n;
  Block** bp = f->blocks.p;
  for (u32 k = 0; k < nb; k++)
    bp[k]->reachable = false;
  static thread_local Vec<Block*> work;
  work.reserve(nb);
  Block** wp = work.p;
  bp[0]->reachable = true;
  wp[0] = bp[0];
  u32 wn = 1, reached = 1;
  while (wn) {
    Block* b = wp[--wn];
    u32 ns = b->succs.n;
    Block** sp = b->succs.p;
    for (u32 k = 0; k < ns; k++) {
      Block* s = sp[k];
      if (!s->reachable) {
        s->reachable = true;
        reached++;
        wp[wn++] = s;
      }
    }
    if (Block* ep = f->padOf(b); ep && !ep->reachable) {
      ep->reachable = true;
      reached++;
      wp[wn++] = ep;
    }
    if (f->hasTraps)
      for (Inst* i : b->insts)
        if (!i->dead && (i->op == Op::LoadTrap || i->op == Op::StoreTrap) && i->tgt[0] && !i->tgt[0]->reachable) {
          i->tgt[0]->reachable = true;
          reached++;
          wp[wn++] = i->tgt[0];
        }
  }
  trimVec(work);
  return reached;
}

// whether s is reached from in, by a search of a few blocks backwards
static bool reachedNear(const Block* s, const Block* in) {
  if (s == in)
    return true;
  const Block* seen[16] = {s};
  for (u32 k = 0, n = 1; k < n; k++)
    for (const Block* p : seen[k]->preds) {
      if (p == in)
        return true;
      u32 j = 0;
      while (j < n && seen[j] != p)
        j++;
      if (j == countof(seen))
        return false;
      if (j == n)
        seen[n++] = p;
    }
  return false;
}

void cutFrom(IRFunc* f, Block* b, const Block* in) {
  if (f->hasTraps || f->ehPads.n)
    return cutUnreachable(f);
  static thread_local Vec<Block*> work;
  work.clear();
  work.push(b);
  while (work.n) {
    b = work.back();
    work.pop();
    while (b->succs.n) {
      Block* s = b->succs[0];
      removeEdge(f, b, s);
      if (s == f->blocks[0])
        continue;
      if (!s->preds.n)
        work.push(s);
      else if (!reachedNear(s, in))
        return cutUnreachable(f);
    }
  }
}

void cutUnreachable(IRFunc* f) {
  markReachable(f);
  for (Block* b : f->blocks)
    if (!b->reachable)
      while (b->succs.n)
        removeEdge(f, b, b->succs[0]);
}

// whether irCleanup detaches users of a in one pass at the end (keeping
// their order) rather than one by one: by the users that are no debug
// markers, so -g keeps the others' order
static bool manyUsers(const Inst* a) {
  if (a->users.n <= 16)
    return false;
  u32 n = 0;
  for (const Inst* u : a->users)
    if (u->op != Op::DbgValue && ++n > 16)
      return true;
  return false;
}

static RIVR_NOINLINE bool irCompactRenumber(IRFunc* f, bool renumber, const u32* dirty, u32 dirtyGen) {
  bool renumbered = false;
  u32 nid = 0, nb = f->blocks.n;
  for (u32 bi = 0; bi < nb; bi++) {
    if (!renumber && dirty && dirty[bi] != dirtyGen)
      continue;
    Block* b = f->blocks[bi];
    Inst** ip = b->insts.p;
    u32 ni = b->insts.n, k = 0;
    for (u32 idx = 0; idx < ni; idx++) {
      Inst* i = ip[idx];
      if (i->dead) {
        i->args.reset();
        if (!i->users.n)
          i->users.reset();
        continue;
      }
      if (renumber && i->op != Op::DbgValue) {
        if (i->id != nid) {
          i->id = nid;
          renumbered = true;
        }
        nid++;
      }
      ip[k++] = i;
    }
    b->insts.n = k;
  }
  if (!renumber)
    return false;
  // debug markers after the others: their ids change none of the others'
  // (only the others' are a change for the analyses)
  if (f->realIds != nid)
    renumbered = true;
  f->realIds = nid;
  for (Block* b : f->blocks)
    for (Inst* i : b->insts)
      if (i->op == Op::DbgValue)
        i->id = nid++;
  f->nextId = nid;
  return renumbered;
}

void irCleanup(IRFunc* f, bool cyclicDce) {
  bool cfgSame = f->cleanCfgEpoch == f->cfgEpoch && f->cleanBlocks == f->blocks.n;
  if (cfgSame && f->cleanEpoch == irEpoch && f->cleanDbg == dbgEpoch && f->cleanNext == f->realIds && (!cyclicDce || f->cleanCyclic))
    return;
  struct CleanupScratch {
    Vec<i32> rpoOrd;
    Vec<Block*> phiBlocks;
    Vec<Inst*> deadWl, wl, slotInsts, slotEnds, dirtyUsers;
    Vec<u32> dirtyStamp;
    Vec<u8> used, live;
    u32 dirtyGen = 0;
    u8 liveMark = 0;
  };
  static thread_local CleanupScratch cs;
  bool hasPhi = false;
  if (!cfgSame) {
    if (f->blocks.n <= 1) {
      if (f->blocks.n) {
        f->blocks[0]->reachable = true;
        f->blocks[0]->id = 0;
      }
      if (f->cleanEpoch == irEpoch && f->cleanDbg == dbgEpoch && f->cleanBlocks == f->blocks.n && f->cleanNext == f->realIds && (!cyclicDce || f->cleanCyclic)) {
        f->cleanCfgEpoch = f->cfgEpoch;
        return;
      }
    } else {
      // reachability from entry (also of edges passes change directly)
      const Vec<Block*>& rpo = irRPO(f);
      bool all = rpo.n == f->blocks.n;
      if (all) {
        for (Block* b : f->blocks)
          b->reachable = true;
        if (f->cleanEpoch == irEpoch && f->cleanDbg == dbgEpoch && f->cleanBlocks == f->blocks.n && f->cleanNext == f->realIds &&
            (!cyclicDce || f->cleanCyclic)) {
          f->cleanCfgEpoch = f->cfgEpoch;
          return;
        }
      } else {
        for (Block* b : f->blocks)
          b->reachable = false;
        for (Block* b : rpo)
          b->reachable = true;
        Vec<Inst*>& dirtyUsers = cs.dirtyUsers;
        dirtyUsers.clear();
        u8 mark = 0;
        u8* uMarkP = nullptr;
        for (Block* b : f->blocks) {
          if (b->reachable)
            continue;
          for (Block* s : b->succs)
            if (s->reachable)
              removePred(s, b);
          for (Inst* i : b->insts) {
            bump(i);
            i->dead = true;
            for (Inst* a : i->args)
              if (a->bb->reachable) {
                if (manyUsers(a)) {
                  if (isMemOrAddrOp(i->op) || isMemOrAddrOp(a->op))
                    memEpoch++;
                  if (!uMarkP) {
                    Vec<u8>& uMarkVec = cs.live;
                    u8& uMark = cs.liveMark;
                    uMark += 2;
                    if (uMark == 0) {
                      uMark = 2;
                      if (uMarkVec.n)
                        memset(uMarkVec.p, 0, uMarkVec.n);
                    }
                    if (uMarkVec.n < f->nextId) {
                      u32 old = uMarkVec.n;
                      uMarkVec.resize(f->nextId);
                      memset(uMarkVec.p + old, 0, f->nextId - old);
                    }
                    mark = uMark;
                    uMarkP = uMarkVec.p;
                  }
                  if (uMarkP[a->id] != mark) {
                    uMarkP[a->id] = mark;
                    dirtyUsers.push(a);
                  }
                } else
                  removeUser(a, i);
              }
            i->args.reset();
            // debug markers that stay lose the value (only they can use one
            // of a block no path reaches)
            for (u32 q = i->users.n; q-- > 0;) {
              Inst* u = i->users[q];
              if (u->op == Op::DbgValue && !u->dead && u->bb->reachable)
                dropArgs(u);
            }
            i->users.reset();
          }
        }
        for (Inst* a : dirtyUsers) {
          removeDeadUsers(a);
          if (irRealUsers(a, 5) <= 4)
            for (Inst* u : a->users)
              u->touched = true;
        }
        dirtyUsers.clear();
        u32 nb = 0;
        for (Block* b : f->blocks)
          if (b->reachable)
            f->blocks[nb++] = b;
        f->blocks.resize(nb);
        f->cfgEpoch++;
        f->rpoEpoch = f->cfgEpoch;
        f->rpoBlocks = nb;
      }
    }
  }

  u32 nb = f->blocks.n;
  if (!cfgSame)
    for (u32 bi = 0; bi < nb; bi++)
      f->blocks[bi]->id = bi;
  bool domFresh = f->domEpoch == f->cfgEpoch && f->domBlocks == nb && f->domOrder.n == nb;
  const i32* dOrd = domFresh ? f->domOrder.p : nullptr;
  if (!dOrd && f->rpoEpoch == f->cfgEpoch && f->rpoBlocks == nb && f->rpo.n == nb) {
    if (cs.rpoOrd.n < nb)
      cs.rpoOrd.resize(nb);
    Block** rp = f->rpo.p;
    i32* op = cs.rpoOrd.p;
    for (u32 k = 0; k < nb; k++)
      op[rp[k]->id] = (i32)k;
    dOrd = op;
  }
  auto canCyclePhi = [&](Block* b) {
    if (!dOrd)
      return true;
    i32 bo = dOrd[b->id];
    for (Block* p : b->preds)
      if (dOrd[p->id] >= bo)
        return true;
    return false;
  };
  auto finish = [&](bool renumbered, bool cleanCyclic) {
    if (renumbered)
      irEpoch++;
    f->cleanEpoch = irEpoch;
    f->cleanDbg = dbgEpoch;
    f->cleanCfgEpoch = f->cfgEpoch;
    f->cleanBlocks = f->blocks.n;
    f->cleanNext = f->realIds;
    f->cleanCyclic = cleanCyclic;
    trimVec(cs.rpoOrd, 65536);
  };

  // phis made trivial by removed predecessors and equal values
  if (nb > 1) {
    Vec<Block*>& phiBlocks = cs.phiBlocks;
    phiBlocks.clear();
    bool phiChanged = false;
    auto simplifyBlockPhis = [&](Block* b) {
      bool bHasPhi = false;
      for (Inst* i : b->insts) {
        if (i->dead)
          continue;
        if (i->op != Op::Phi)
          break;
        Inst* same = nullptr;
        bool trivial = true;
        for (Inst* a : i->args) {
          if (a == i || a == same)
            continue;
          if (same) {
            trivial = false;
            break;
          }
          same = a;
        }
        if (!trivial || !same) {
          bHasPhi = true;
          continue;
        }
        replaceAllUses(i, same);  // its debug markers too
        killInst(i);
        phiChanged = true;
      }
      return bHasPhi;
    };
    for (Block* b : f->blocks) {
      if (!b->insts.n || (!b->insts[0]->dead && b->insts[0]->op != Op::Phi))
        continue;
      if (simplifyBlockPhis(b))
        phiBlocks.push(b);
    }
    while (phiChanged) {
      phiChanged = false;
      u32 k = 0;
      for (u32 j = 0; j < phiBlocks.n; j++) {
        Block* b = phiBlocks[j];
        if (simplifyBlockPhis(b))
          phiBlocks[k++] = b;
      }
      phiBlocks.n = k;
    }
    for (Block* b : phiBlocks)
      if (canCyclePhi(b)) {
        hasPhi = true;
        break;
      }
    trimVec(phiBlocks);
  }

  if (!hasPhi || !cyclicDce) {
    auto hasRealUser = [](Inst* i) {
      Inst** up = i->users.p;
      u32 nu = i->users.n;
      for (u32 k = 0; k < nu; k++) {
        Inst* u = up[k];
        if (!u->dead && u->op != Op::DbgValue)
          return true;
      }
      return false;
    };
    Vec<Inst*>& deadWl = cs.deadWl;
    deadWl.clear();
    Vec<u32>& dirtyStamp = cs.dirtyStamp;
    u32& dirtyGen = cs.dirtyGen;
    if (dirtyStamp.n < nb)
      dirtyStamp.resize(nb);
    if (++dirtyGen == 0) {
      dirtyStamp.fill(0);
      dirtyGen = 1;
    }
    u32* dSp = dirtyStamp.p;
    bool hasDbg = f->dbgVars.n != 0;
    bool hasSlots = f->slots.n != 0;
    Vec<Inst*>&slotInsts = cs.slotInsts, &slotEnds = cs.slotEnds, &dirtyUsers = cs.dirtyUsers;
    slotInsts.clear();
    slotEnds.clear();
    dirtyUsers.clear();
    u8 mark = 0;
    u8* uMarkP = nullptr;
    bool deadAny = false, slotDead = false, sawPhi = false;
    u32 alive = 0, dbgAlive = 0;  // (renumbering goes by the others)
    auto detachUser = [&](Inst* a, Inst* u) {
      if (manyUsers(a)) {
        bump(u);
        if (isMemOrAddrOp(u->op) || isMemOrAddrOp(a->op))
          memEpoch++;
        if (!uMarkP) {
          Vec<u8>& uMarkVec = cs.live;
          u8& uMark = cs.liveMark;
          uMark += 2;
          if (uMark == 0) {
            uMark = 2;
            if (uMarkVec.n)
              memset(uMarkVec.p, 0, uMarkVec.n);
          }
          if (uMarkVec.n < f->nextId) {
            u32 old = uMarkVec.n;
            uMarkVec.resize(f->nextId);
            memset(uMarkVec.p + old, 0, f->nextId - old);
          }
          mark = uMark;
          uMarkP = uMarkVec.p;
        }
        if (uMarkP[a->id] != mark) {
          uMarkP[a->id] = mark;
          dirtyUsers.pushFast(a);
        }
        return true;
      }
      removeUser(a, u);
      return false;
    };
    auto killDead = [&](Inst* i) {
      if (i->op == Op::Slot)
        slotDead = true;
      i->dead = true;
      if (hasDbg)
        for (Inst* u : i->users)
          if (u->op == Op::DbgValue && !u->dead && !markOperand(u, i)) {
            for (Inst* a : u->args)
              if (a != i && !a->dead)
                detachUser(a, u);
            u->args.reset();
          }
      i->users.reset();
      for (Inst* a : i->args)
        if (!a->dead && !detachUser(a, i) && (!hasDbg ? !a->users.n : !hasRealUser(a)) && isPure(a->op) && !a->vol)
          deadWl.pushFast(a);
      i->args.reset();
      dSp[i->bb->id] = dirtyGen;
      deadAny = true;
    };
    for (u32 bi = nb; bi-- > 0;) {
      Block* b = f->blocks[bi];
      Inst** ip = b->insts.p;
      u32 ni = b->insts.n;
      if (!hasSlots && !hasDbg) {
        for (u32 idx = ni; idx-- > 0;) {
          Inst* i = ip[idx];
          if (i->dead) {
            dSp[bi] = dirtyGen;
            deadAny = true;
            continue;
          }
          if (i->users.n) {
            alive++;
            continue;
          }
          Op op = i->op;
          if (isPure(op) && !i->vol)
            killDead(i);
          else
            alive++;
        }
      } else {
        for (u32 idx = ni; idx-- > 0;) {
          Inst* i = ip[idx];
          if (i->dead) {
            if (i->op == Op::Slot)
              slotDead = true;
            dSp[bi] = dirtyGen;
            deadAny = true;
            continue;
          }
          Op op = i->op;
          if (hasSlots) {
            if (op == Op::Slot)
              slotInsts.pushFast(i);
            else if (op == Op::SlotEnd) {
              slotEnds.pushFast(i);
              alive++;
              continue;
            }
          } else if (op == Op::SlotEnd) {
            alive++;
            continue;
          }
          if (!hasDbg && i->users.n) {
            alive++;
            continue;
          }
          if (op != Op::DbgValue && isPure(op) && !i->vol && (!hasDbg || !hasRealUser(i)))
            killDead(i);
          else {
            alive++;
            dbgAlive += op == Op::DbgValue;
          }
        }
      }
      if (!sawPhi && canCyclePhi(b)) {
        for (u32 idx = 0; idx < ni; idx++) {
          Inst* i = ip[idx];
          if (i->dead)
            continue;
          if (i->op == Op::Phi)
            sawPhi = true;
          break;
        }
      }
    }
    while (deadWl.n || dirtyUsers.n) {
      while (deadWl.n) {
        Inst* i = deadWl.back();
        deadWl.pop();
        if (!i->dead && (!hasDbg ? !i->users.n : !hasRealUser(i)) && isPure(i->op) && !i->vol) {
          killDead(i);
          alive--;
        }
      }
      if (!dirtyUsers.n)
        break;
      u32 dn = dirtyUsers.n;
      for (u32 di = 0; di < dn; di++) {
        Inst* a = dirtyUsers[di];
        uMarkP[a->id] = 0;
        if (a->dead)
          continue;
        u32 w = 0;
        for (u32 k = 0; k < a->users.n; k++) {
          Inst* u = a->users[k];
          if (!u->dead && !(u->op == Op::DbgValue && !u->args.n))
            a->users[w++] = u;
        }
        a->users.n = w;
        if ((!hasDbg ? !a->users.n : !hasRealUser(a)) && isPure(a->op) && !a->vol)
          deadWl.push(a);
      }
      dirtyUsers.clear();
    }
    trimVec(deadWl, 65536);
    trimVec(dirtyUsers, 65536);
    if (slotEnds.n && slotDead) {
      Vec<u8>& used = cs.used;
      if (used.n < f->slots.n)
        used.resize(f->slots.n);
      memset(used.p, 0, f->slots.n);
      for (Inst* s : slotInsts)
        if (!s->dead)
          used.p[(u32)s->imm] = 1;
      for (Inst* e : slotEnds)
        if (!e->dead && !used.p[(u32)e->imm]) {
          e->args.reset();
          e->users.reset();
          e->dead = true;
          dSp[e->bb->id] = dirtyGen;
          deadAny = true;
          alive--;
        }
      trimVec(used);
    }
    u32 real = alive - dbgAlive;
    bool renumber = f->realIds > real + (real >> 2) + 64;
    bool renumbered = (deadAny || renumber) && irCompactRenumber(f, renumber, dSp, dirtyGen);
    trimVec(dirtyStamp, 65536);
    finish(renumbered, cyclicDce || !sawPhi);
    return;
  }

  // dead code elimination: live is what effects and terminators read,
  // transitively (mark and sweep), which also removes cycles of phis and
  // their steps (an induction variable a counted loop no longer tests)
  Vec<Inst*>& wl = cs.wl;
  wl.reserve(f->nextId);
  Inst** wlP = wl.p;
  u32 wlN = 0;
  Vec<u8>& live = cs.live;
  u8& liveMark = cs.liveMark;
  liveMark += 2;
  if (liveMark == 0) {
    liveMark = 2;
    if (live.n)
      memset(live.p, 0, live.n);
  }
  if (live.n < f->nextId) {
    u32 old = live.n;
    live.resize(f->nextId);
    memset(live.p + old, 0, f->nextId - old);
  }
  u8 mark = liveMark;
  u8* liveP = live.p;
  Vec<Inst*>&slotInsts = cs.slotInsts, &slotEnds = cs.slotEnds;
  slotInsts.clear();
  slotEnds.clear();
  bool hasSlots = f->slots.n != 0;
  u32 totalAlive = 0, deadSeen = 0, dbgSeen = 0, liveCount = 0;
  for (Block* b : f->blocks) {
    Inst** ip = b->insts.p;
    u32 ni = b->insts.n;
    for (u32 idx = 0; idx < ni; idx++) {
      Inst* i = ip[idx];
      if (i->dead) {
        deadSeen++;
        continue;
      }
      totalAlive++;
      Op op = i->op;
      if (op == Op::DbgValue) {
        dbgSeen++;
        continue;
      }
      if (op == Op::SlotEnd) {
        if (hasSlots)
          slotEnds.push(i);
        continue;
      }
      if (hasSlots && op == Op::Slot)
        slotInsts.push(i);
      if (!isPure(op) || i->vol) {
        liveP[i->id] = mark;
        liveCount++;
        if (i->args.n)
          wlP[wlN++] = i;
      }
    }
  }
  while (wlN) {
    Inst* i = wlP[--wlN];
    Inst** ap = i->args.p;
    u32 na = i->args.n;
    for (u32 k = 0; k < na; k++) {
      Inst* a = ap[k];
      if (!a->dead && liveP[a->id] != mark) {
        liveP[a->id] = mark;
        liveCount++;
        if (a->op > Op::Func && a->args.n)
          wlP[wlN++] = a;
      }
    }
  }
  // the end of a slot stays while its address is used
  if (slotEnds.n) {
    Vec<u8>& used = cs.used;
    if (used.n < f->slots.n)
      used.resize(f->slots.n);
    memset(used.p, 0, f->slots.n);
    for (Inst* s : slotInsts)
      if (liveP[s->id] == mark)
        used.p[(u32)s->imm] = 1;
    for (Inst* e : slotEnds)
      if (used.p[(u32)e->imm]) {
        liveP[e->id] = mark;
        liveCount++;
      }
    trimVec(used);
  }

  bool renumbered = false;
  if (liveCount + dbgSeen == totalAlive) {
    u32 real = totalAlive - dbgSeen;
    bool renumber = f->realIds > real + (real >> 2) + 64;
    if (deadSeen || renumber)
      renumbered = irCompactRenumber(f, renumber, nullptr, 0);
  } else {
    // kill dead values (marking their debug markers unavailable), compact and renumber
    Vec<Inst*>& dirtyUsers = cs.dirtyUsers;
    dirtyUsers.clear();
    auto detachUser = [&](Inst* a, Inst* u) {
      if (manyUsers(a)) {
        // as removeUser (a's debug markers count here, -g must not change the code)
        bump(u);
        if (isMemOrAddrOp(u->op) || isMemOrAddrOp(a->op))
          memEpoch++;
        if (liveP[a->id] == mark) {
          liveP[a->id] = mark | 1;
          dirtyUsers.push(a);
        }
      } else
        removeUser(a, u);
    };
    u32 real = 0;
    for (Block* b : f->blocks) {
      Inst** ip = b->insts.p;
      u32 ni = b->insts.n, k = 0;
      for (u32 idx = 0; idx < ni; idx++) {
        Inst* i = ip[idx];
        if (i->dead) {
          i->args.reset();
          if (!i->users.n)
            i->users.reset();
          continue;
        }
        if ((liveP[i->id] & ~1u) != mark && i->op != Op::DbgValue) {
          for (Inst* u : i->users)
            if (u->op == Op::DbgValue && !(i->args.n && (liveP[i->args[0]->id] & ~1u) == mark && markOperand(u, i))) {
              for (Inst* a : u->args)
                if (a != i && !a->dead && (liveP[a->id] & ~1u) == mark)
                  detachUser(a, u);
              u->args.reset();
            }
          i->users.reset();
          for (Inst* a : i->args)
            if (!a->dead && (liveP[a->id] & ~1u) == mark)
              detachUser(a, i);
          i->args.reset();
          i->dead = true;
          continue;
        }
        real += i->op != Op::DbgValue;
        ip[k++] = i;
      }
      b->insts.n = k;
    }
    for (Inst* a : dirtyUsers) {
      u32 w = 0;
      for (u32 k = 0; k < a->users.n; k++) {
        Inst* u = a->users[k];
        if (!u->dead && !(u->op == Op::DbgValue && !u->args.n))
          a->users[w++] = u;
      }
      a->users.n = w;
    }
    trimVec(dirtyUsers, 65536);
    if (f->realIds > real + (real >> 2) + 64)
      renumbered = irCompactRenumber(f, true, nullptr, 0);
  }
  finish(renumbered, true);
  trimVec(wl, 65536);
  if (live.cap > 65536) {
    live.reset();
    liveMark = 0;
  }
  trimVec(slotInsts, 65536);
  trimVec(slotEnds, 65536);
}

void irPrint(IRModule& m, FILE* out, const Vec<u8>* only) {
  for (IRFunc* f : m.funcs) {
    if (only && !(*only)[f->index])
      continue;
    static const char* tyNames[] = {"void", "w", "i64", "i32", "f16", "f32", "f64", "f128"};
    fprintf(out, "fn %s(%u)%s%s {\n", S(f->name), f->nparams, f->retVal ? " -> " : "", f->retVal ? tyNames[f->retTy] : "");
    for (u32 s = 0; s < f->slots.n; s++)
      fprintf(out, "  slot%u: %u bytes, align %u\n", s, f->slots[s].size, f->slots[s].align);
    for (Block* b : f->blocks) {
      fprintf(out, "b%u:", b->id);
      if (b->preds.n) {
        fprintf(out, "  ; preds");
        for (Block* p : b->preds)
          fprintf(out, " b%u", p->id);
      }
      fputc('\n', out);
      for (Inst* i : b->insts) {
        fprintf(out, "  ");
        static const char* vecNames[] = {"v8", "v16", "v32", "v64", "vf32", "vf64", "vf16"};
        if (isVecTy(i->ty))
          fprintf(out, "%%%u:%s = ", i->id, vecNames[i->ty - IT_V8]);
        else if (isFloatTy(i->ty))
          fprintf(out, "%%%u:f%u = ", i->id, floatBits(i->ty));
        else if (isWideTy(i->ty))
          fprintf(out, "%%%u:i%u = ", i->id, i->ty == IT_I64 ? 64 : 32);
        else if (i->ty != IT_VOID)
          fprintf(out, "%%%u = ", i->id);
        fprintf(out, "%s", opName(i->op));
        switch (i->op) {
        case Op::Const:
          if (i->ty == IT_F64) {
            double d;
            memcpy(&d, &i->imm, 8);
            fprintf(out, " %.17g", d);
          } else if (i->ty == IT_F32) {
            float fl;
            u32 u = (u32)i->imm;
            memcpy(&fl, &u, 4);
            fprintf(out, " %.9g", fl);
          } else if (i->ty == IT_F16)
            fprintf(out, " %.5g", decodeFloat(IT_F16, i->imm));
          else
            fprintf(out, " %lld", (long long)i->imm);
          break;
        case Op::FToI:
          if (i->imm)
            fprintf(out, i->imm == 1 ? ".lo" : ".hi");
          fprintf(out, ".%c", i->sign ? 's' : 'u');
          break;
        case Op::LtC: fprintf(out, ".%c%s", i->sign ? 's' : 'u', i->imm ? ".not" : ""); break;
        case Op::IToF:
        case Op::Ext64: fprintf(out, ".%c", i->sign ? 's' : 'u'); break;
        case Op::VLoad:
          if (i->aux == 1 || i->aux == 3)
            fprintf(out, i->aux == 1 ? ".ff" : ".block");
          if (i->imm)
            fprintf(out, i->aux == 4 ? ".blocks%lld" : ".seg%lld", (long long)i->imm);
          break;
        case Op::VStore:
          if (i->sign)
            fprintf(out, ".u");
          if (i->imm)
            fprintf(out, i->aux == 4 ? ".blocks%lld.%u" : ".seg%lld", (long long)i->imm, i->size);
          break;
        case Op::VExtract: fprintf(out, "%u.%lld", i->size * 8, (long long)i->imm); break;
        case Op::VZip: fprintf(out, "%lld", (long long)i->imm); break;
        case Op::VUnpack:
        case Op::VField: fprintf(out, "%lld.%c", (long long)i->imm, i->sign ? 's' : 'u'); break;
        case Op::VNarrow:
          if (i->aux)
            fprintf(out, ".%c", i->aux == 1 ? 's' : 'u');
          break;
        case Op::VDotB:
          fprintf(out, ".%lld%s", (long long)i->imm, i->aux == 2 ? ".u" : i->aux ? ".b"
                                                                                 : "");
          break;
        case Op::FMA:
          if (i->aux)
            fprintf(out, ".madd");
          break;
        case Op::VaStack:
        case Op::VaSaved:
        case Op::Arg:
          fprintf(out, " %lld", (long long)i->imm);
          if (i->aux)
            fprintf(out, ".w%u", i->aux - 1);
          break;
        case Op::Slot:
        case Op::SlotEnd: fprintf(out, " slot%lld", (long long)i->imm); break;
        case Op::Global: fprintf(out, " %s%s", m.globals[i->imm].tls ? "tls:" : "", S(m.globals[i->imm].name)); break;
        case Op::SExt:
        case Op::ZExt:
        case Op::RotL:
        case Op::RotR:
        case Op::Bswap:
        case Op::Clz:
        case Op::Ctz:
        case Op::Popcnt:
        case Op::BitRev:
        case Op::Clmul:
        case Op::ClmulH:
        case Op::UAddSat:
        case Op::VLen:
        case Op::VLoaded:
        case Op::VLanes:
        case Op::VRed:
        case Op::FRound:
        case Op::Prefetch:
        case Op::Safepoint: fprintf(out, "%lld", (long long)i->imm); break;
        case Op::Eq:
        case Op::Ne:
        case Op::LtS:
        case Op::LeS:
        case Op::LtU:
        case Op::LeU:
        case Op::FMin:
        case Op::FMax:
          if (i->imm)
            fprintf(out, "%lld", (long long)i->imm);
          break;
        case Op::Load: fprintf(out, "%c%u%s", i->sign ? 's' : 'u', i->size * 8, i->vol ? " volatile" : ""); break;
        case Op::LoadTrap: fprintf(out, "%c%u -> B%u", i->sign ? 's' : 'u', i->size * 8, i->tgt[0] ? i->tgt[0]->id : 0); break;
        case Op::Store: fprintf(out, "%u%s", i->size * 8, i->vol ? " volatile" : ""); break;
        case Op::StoreTrap: fprintf(out, "%u -> B%u", i->size * 8, i->tgt[0] ? i->tgt[0]->id : 0); break;
        case Op::PatchJmp: fprintf(out, " tag=%u", i->aux); break;
        case Op::VShuffle:
        case Op::VByteShiftL:
        case Op::VByteShiftR: fprintf(out, " 0x%x", (unsigned)(i->imm & 0xff)); break;
        case Op::VInsertLane: fprintf(out, "%u.%lld", (i->size ? i->size : laneBytes(i->ty)) * 8, (long long)i->imm); break;
        case Op::AtomicRmw: {
          if (isFence(i)) {
            static const char* const kinds[] = {"", " acquire", " release", " acq_rel", " pre_load", " post_load", " pre_store", " pre_store_sc", " post_store"};
            static_assert(countof(kinds) == FENCE_KINDS);
            fprintf(out, "fence%s", kinds[fenceKind(i)]);
            break;
          }
          const char* sub = i->imm == AO_ADD ? "add" : i->imm == AO_OR ? "or"
                                                   : i->imm == AO_AND  ? "and"
                                                   : i->imm == AO_XOR  ? "xor"
                                                   : i->imm == AO_XCHG ? "xchg"
                                                   : i->imm == AO_LOAD ? "load"
                                                                       : "?";
          fprintf(out, "%u %s", i->size * 8, sub);
          break;
        }
        case Op::AtomicCmpXchg: fprintf(out, "%u", i->size * 8); break;
        case Op::Crc32: fprintf(out, "%s%u", i->aux ? "c" : "", i->size * 8); break;
        case Op::Call:
        case Op::Func: fprintf(out, " %s%s", S(m.funcs[i->imm]->name), i->vol ? " nothrow" : ""); break;
        case Op::CallInd: fputs(i->vol ? " nothrow" : "", out); break;
        case Op::Asm:
          fprintf(out, " #%lld%s", (long long)i->imm, i->vol ? " volatile" : "");
          break;
        default: break;
        }
        for (u32 k = 0; k < i->args.n; k++)
          fprintf(out, "%s%%%u", k ? ", " : " ", i->args[k]->id);
        if (i->op == Op::Br)
          fprintf(out, " b%u", i->tgt[0]->id);
        if (i->op == Op::CondBr)
          fprintf(out, ", b%u, b%u", i->tgt[0]->id, i->tgt[1]->id);
        // the estimated probability of tgt[0] in permille
        if ((i->op == Op::CondBr || i->op == Op::CountBr) && i->aux)
          fprintf(out, " p%u", i->aux - 1);
        if (i->op == Op::CountBr)
          fprintf(out, " b%u, b%u", i->tgt[0]->id, i->tgt[1]->id);
        if (i->op == Op::Switch || i->op == Op::JumpTable)
          for (u32 k = 0; k < i->bb->succs.n; k++)
            fprintf(out, "%sb%u", k ? ", " : " -> ", i->bb->succs[k]->id);
        if (i->op == Op::JumpTable && i->imm)
          fprintf(out, " (+%lld)", (long long)i->imm);
        fputc('\n', out);
      }
    }
    fprintf(out, "}\n\n");
  }
}

static u32 postorder(Block* entry, u32 mark, u32 maxBlocks, Vec<Block*>& out, Block* const* ehPads = nullptr, bool hasTraps = false) {
  // explicit stack, deep CFGs must not overflow the native stack
  struct Frame {
    Block* b;
    u32 next;
  };
  static thread_local Vec<Frame> st;
  st.reserve(maxBlocks);
  out.reserve(maxBlocks);
  Frame* stP = st.p;
  u32 stN = 0;
  Block** outP = out.p;
  u32 outN = 0;
  entry->visit = mark;
  Block* cur = entry;
  u32 idx = 0;
  auto extraSucc = [&](Block* b, u32 k) -> Block* {
    if (k < b->succs.n)
      return b->succs.p[k];
    k -= b->succs.n;
    if (b->ehPadIdx) {
      if (!k)
        return ehPads[b->ehPadIdx - 1];
      k--;
    }
    if (hasTraps)
      for (Inst* i : b->insts)
        if (!i->dead && (i->op == Op::LoadTrap || i->op == Op::StoreTrap) && i->tgt[0]) {
          if (!k)
            return i->tgt[0];
          k--;
        }
    return nullptr;
  };
  auto hasAnySucc = [&](Block* b) -> bool {
    if (b->succs.n || b->ehPadIdx)
      return true;
    if (hasTraps)
      for (Inst* i : b->insts)
        if (!i->dead && (i->op == Op::LoadTrap || i->op == Op::StoreTrap) && i->tgt[0])
          return true;
    return false;
  };
  for (;;) {
    bool pushed = false;
    while (Block* s = extraSucc(cur, idx)) {
      idx++;
      if (s->visit != mark) {
        s->visit = mark;
        if (hasAnySucc(s)) {
          stP[stN++] = Frame{cur, idx};
          cur = s;
          idx = 0;
          pushed = true;
          break;
        }
        outP[outN++] = s;
      }
    }
    if (pushed)
      continue;
    outP[outN++] = cur;
    if (!stN)
      break;
    Frame top = stP[--stN];
    cur = top.b;
    idx = top.next;
  }
  trimVec(st);
  return outN;
}

const Vec<Block*>& irRPO(IRFunc* f) {
  if (f->rpoEpoch == f->cfgEpoch && f->rpoBlocks == f->blocks.n && f->rpo.n)
    return f->rpo;
  static thread_local u32 rpoMark = 0;
  if (++rpoMark == 0) {
    rpoMark = 1;
    for (Block* b : f->blocks)
      b->visit = 0;
  }
  static thread_local Vec<Block*> po;
  u32 n = postorder(f->blocks[0], rpoMark, f->blocks.n, po, f->ehPads.p, f->hasTraps);
  f->rpo.resize(n);
  Block** dst = f->rpo.p;
  Block** src = po.p;
  for (u32 k = 0; k < n; k++)
    dst[k] = src[n - 1 - k];
  trimVec(po);
  f->rpoEpoch = f->cfgEpoch;
  f->rpoBlocks = f->blocks.n;
  return f->rpo;
}

void reversePostorder(IRFunc* f, Vec<Block*>& rpo) {
  const Vec<Block*>& cached = irRPO(f);
  rpo.resize(cached.n);
  if (cached.n)
    memcpy(rpo.p, cached.p, (size_t)cached.n * sizeof(Block*));
}

// A landing pad is entered out of the middle of the blocks it covers: for the
// dominators from the function's entry, so no value but the entry's reaches it.
void ensureDominators(IRFunc* f) {
  u32 nb = f->blocks.n;
  if (f->domEpoch == f->cfgEpoch && f->domBlocks == nb && f->domOrder.n == nb && f->domIdom.n == nb && f->domIn.n == nb &&
      f->domOut.n == nb) {
    irRPO(f);
    return;
  }
  Block** bp = f->blocks.p;
  for (u32 k = 0; k < nb; k++)
    bp[k]->id = k;
  f->domTree = true;
  f->rpo.clear();
  f->domOrder.assign(nb, -1);
  f->domIdom.clear();
  if (nb) {
    auto next = [&](u32 v, u32 k) {
      Block* b = bp[v];
      if (k < b->succs.n)
        return b->succs.p[k]->id;
      k -= b->succs.n;
      if (b->ehPadIdx) {
        if (!k)
          return f->ehPads[b->ehPadIdx - 1]->id;
        k--;
      }
      if (f->hasTraps)
        for (Inst* i : b->insts)
          if (!i->dead && (i->op == Op::LoadTrap || i->op == Op::StoreTrap) && i->tgt[0]) {
            if (!k)
              return i->tgt[0]->id;
            k--;
          }
      return GRAPH_END;
    };
    Vec<u8> isTrapTgt;
    if (f->hasTraps) {
      isTrapTgt.assign(nb, 0);
      for (u32 k = 0; k < nb; k++)
        for (Inst* i : bp[k]->insts)
          if (!i->dead && (i->op == Op::LoadTrap || i->op == Op::StoreTrap) && i->tgt[0])
            isTrapTgt[i->tgt[0]->id] = 1;
    }
    graphDominators(
        nb, 0, next, [&](u32 v) { return bp[v]->isEhPad || (isTrapTgt.n && isTrapTgt[v] != 0); }, f->domIdom);
    f->domTree = domScratch.tree;
    for (u32 k = domScratch.post.n; k-- > 0;) {
      f->domOrder[domScratch.post[k]] = (i32)f->rpo.n;
      f->rpo.push(bp[domScratch.post[k]]);
    }
    domScratch.trim();
  }
  graphIntervals(f->domIdom, 0, f->domIn, f->domOut);
  f->rpoEpoch = f->domEpoch = f->cfgEpoch;
  f->rpoBlocks = f->domBlocks = nb;
}

void LoopHeaders::compute() {
  if (epoch == f->cfgEpoch && f->domEpoch == epoch && at.n == f->blocks.n)
    return;
  ensureDominators(f);
  epoch = f->domEpoch;
  made.clear();
  at.resize(f->blocks.n);
  for (u32 k = 0; k < at.n; k++)
    at[k] = f->blocks[k];
}

bool LoopHeaders::is(Block* h, bool fresh) {
  if (h->preds.n < 2)
    return false;
  bool quick = holds() && h->preds.n == 2 && h->reachable && known(h);
  for (Block* p : h->preds)
    quick = quick && (known(p) || (fresh && !dominates(h, p)));
  quick = quick && irLoopHeader(f, h);
  if (quick && !verify)
    return true;
  compute();
  const bool loop = known(h) && irLoopHeader(f, h);
  if (quick && !loop)
    fatal("verify-ir in '%s' B%u: a loop by old dominators only", S(f->name), h->id);
  return loop;
}

// a block made since: the blocks of then that lead to it through others made since dominate it together
Block* LoopHeaders::then(Block* b) {
  if (known(b))
    return b;
  if (made.n < f->blocks.n)
    made.resize(f->blocks.n);
  if (made[b->id])
    return made[b->id];
  IdVec<u8> seen;
  seen.resize(f->blocks.n);
  Vec<Block*> work;
  auto visit = [&](Block* x) {
    if (!seen[x->id])
      work.push(x);
    seen[x->id] = 1;
  };
  visit(b);
  Block* d = nullptr;
  for (u32 k = 0; k < work.n; k++) {
    const Block* x = work[k];
    for (Block* p : x->preds) {
      Block* q = known(p) ? p : made[p->id];
      if (!q) {
        visit(p);
        continue;
      }
      if (!f->domIn[q->id])
        continue;
      d = d ? d : q;
      while (!irDominates(f, d, q))
        d = at[(u32)f->domIdom[d->id]];
    }
  }
  return d ? made[b->id] = d : b;
}

// under --verify-ir: the blocks of then still have the dominators among them that they had
void LoopHeaders::check() {
  const Vec<Block*> was = std::move(at);
  Vec<Block*> up;
  up.assign(was.n, nullptr);
  for (u32 k = 1; k < was.n; k++)
    if (f->domIn[k])
      up[k] = was[(u32)f->domIdom[k]];
  compute();
  Vec<u8> old;
  old.assign(at.n, 0);
  for (Block* b : was)
    old[b->id] = 1;
  for (u32 k = 1; k < was.n; k++) {
    Block* d = was[k];
    if (!up[k] || !f->domIn[d->id])
      continue;
    do
      d = at[(u32)f->domIdom[d->id]];
    while (!old[d->id]);
    if (d != up[k])
      fatal("verify-ir in '%s' B%u: other dominators after a change of loops", S(f->name), was[k]->id);
  }
}

// Clear ehPadIdx on blocks that cannot throw; drop f->hasEh when none remain.
bool pruneDeadEh(IRFunc* f, const Vec<u8>* noThrow) {
  if (!f->hasEh)
    return false;
  bool changed = false;
  bool anyEh = false;
  for (Block* b : f->blocks) {
    if (!b->ehPadIdx)
      continue;
    bool canThrow = false;
    for (Inst* i : b->insts) {
      if (i->dead)
        continue;
      if ((i->op == Op::CallInd && !i->vol) || i->op == Op::Asm) {
        canThrow = true;
        break;
      }
      if (i->op == Op::Call && !i->vol) {
        u32 ci = (u32)i->imm;
        if (!noThrow || ci >= noThrow->n || !(*noThrow)[ci]) {
          canThrow = true;
          break;
        }
      }
    }
    if (!canThrow) {
      b->ehPadIdx = 0;
      b->ehAction = 0;
      changed = true;
    } else {
      anyEh = true;
    }
  }
  if (!anyEh) {
    f->ehPads.clear();
    f->ehTypes.clear();
    f->ehActions.clear();
    f->hasEh = false;
    changed = true;
  }
  if (changed)
    f->cfgEpoch++;
  return changed;
}

void dominatorTree(IRFunc* f, Vec<Block*>& rpo, Vec<i32>& order, Vec<i32>& idom) {
  ensureDominators(f);
  u32 nb = f->blocks.n;
  u32 rpoN = f->rpo.n;
  rpo.resize(rpoN);
  if (rpoN)
    memcpy(rpo.p, f->rpo.p, (size_t)rpoN * sizeof(Block*));
  order.resize(nb);
  idom.resize(nb);
  if (nb) {
    memcpy(order.p, f->domOrder.p, (size_t)nb * sizeof(i32));
    memcpy(idom.p, f->domIdom.p, (size_t)nb * sizeof(i32));
  }
}

void irLoopBody(IRFunc* f, Block* header, const Vec<Block*>& latches, Vec<u8>& in, Vec<Block*>* body, const Vec<Block*>* rpo) {
  in.assign(f->blocks.n, 0);
  Vec<Block*> own, &work = body ? *body : own;
  work.clear();
  auto add = [&](Block* b) {
    if (!in[b->id]) {
      in[b->id] = 1;
      work.push(b);
    }
  };
  add(header);
  for (Block* l : latches)
    add(l);
  for (u32 k = 1; k < work.n; k++) {
    Block* b = work[k];  // the vector may move
    for (Block* p : b->preds)
      add(p);
  }
  if (body && rpo) {
    body->clear();
    for (Block* b : *rpo)
      if (in[b->id])
        body->push(b);
  } else if (body) {
    msort(*body, [](Block* a, Block* b) { return a->id < b->id; });
  }
}

void irLoopBody(IRFunc* f, Block* header, Block* latch, Vec<u8>& in, Vec<Block*>* body, const Vec<Block*>* rpo) {
  Vec<Block*> one;
  one.push(latch);
  irLoopBody(f, header, one, in, body, rpo);
}

bool irMatchLoopHeader(const IRFunc* f, Block* H, Block*& P, u32& pk, Vec<Block*>& latches) {
  if (H->preds.n < 2)
    return false;
  P = nullptr;
  latches.clear();
  for (u32 k = 0; k < H->preds.n; k++) {
    Block* p = H->preds[k];
    if (irDominates(f, H, p)) {
      latches.push(p);
    } else {
      if (P)
        return false;
      P = p;
      pk = k;
    }
  }
  return P && latches.n;
}

bool irMatchSingleLatch(const IRFunc* f, Block* H, CountedLoop& cl, bool singlePreheader) {
  cl = CountedLoop{};
  cl.H = H;
  if (H->preds.n < 2)
    return false;
  u32 entries = 0;
  for (u32 k = 0; k < H->preds.n; k++) {
    Block* p = H->preds[k];
    if (irDominates(f, H, p)) {
      if (cl.L)
        return false;
      cl.L = p;
      cl.lk = k;
    } else {
      if (singlePreheader && cl.P)
        return false;
      cl.P = p;
      cl.pk = k;
      entries++;
    }
  }
  if (!cl.L || !entries)
    return false;
  if (entries > 1)
    cl.P = nullptr;
  return true;
}

void moveEdge(IRFunc* f, Block* p, Block* oldSucc, Block* newSucc) {
  irEpoch++;
  f->cfgEpoch++;
  for (u32 k = 0; k < oldSucc->preds.n; k++) {
    if (oldSucc->preds[k] != p)
      continue;
    oldSucc->preds.erase(k);
    for (Inst* i : oldSucc->insts) {
      if (i->op != Op::Phi || i->dead)
        continue;
      removeUser(i->args[k], i);
      i->args.erase(k);
    }
    break;
  }
  for (Block*& s : p->succs)
    if (s == oldSucc) {
      s = newSucc;
      break;
    }
  if (Inst* t = p->term())
    if (hasTgt(t->op))
      for (u32 q = 0; q < countof(t->tgt); q++)
        if (t->tgt[q] == oldSucc) {
          t->tgt[q] = newSucc;
          break;
        }
  newSucc->preds.push(p);
}

Block* decided(Inst* t, i64 v) {
  if (t->op == Op::CondBr)
    return t->tgt[v ? 0 : 1];
  if (t->op == Op::Switch) {
    for (u32 k = 1; k < t->args.n; k++)
      if (t->args[k]->imm == v)
        return t->bb->succs[k];
    return t->bb->succs[0];
  }
  if (t->op == Op::JumpTable) {
    u32 n = t->bb->succs.n;
    if (v < 0 || (u64)v >= n + (u64)t->imm)
      return nullptr;
    return t->bb->succs[std::min((u32)v, n - 1)];
  }
  return t->tgt[0];
}

void removeEdge(IRFunc* f, Block* from, Block* to) {
  irEpoch++;
  f->cfgEpoch++;
  for (u32 k = 0; k < to->preds.n; k++) {
    if (to->preds[k] != from)
      continue;
    to->preds.erase(k);
    for (Inst* i : to->insts) {
      if (i->op != Op::Phi || i->dead)
        continue;
      removeUser(i->args[k], i);
      i->args.erase(k);
    }
    break;
  }
  for (u32 k = 0; k < from->succs.n; k++)
    if (from->succs[k] == to) {
      from->succs.erase(k);
      break;
    }
}

// all edges of from, in time linear in its successors' predecessors
void removeOutEdges(IRFunc* f, Block* from) {
  irEpoch++;
  f->cfgEpoch++;
  for (Block* to : from->succs) {
    u32 n = 0;
    while (n < to->preds.n && to->preds[n] != from)
      n++;
    if (n == to->preds.n)
      continue;
    for (Inst* i : to->insts) {
      if (i->op != Op::Phi || i->dead)
        continue;
      u32 q = n;
      for (u32 k = n; k < to->preds.n; k++)
        if (to->preds[k] == from)
          removeUser(i->args[k], i);
        else
          i->args[q++] = i->args[k];
      i->args.resize(q);
    }
    for (u32 k = n; k < to->preds.n; k++)
      if (to->preds[k] != from)
        to->preds[n++] = to->preds[k];
    to->preds.resize(n);
  }
  from->succs.clear();
}

// the integer registers a loop takes (MaxLive): the invariants it reads, and the most values of the
// loop live at once in one block (a value of another block from the
// block's start, one used in another block to its end)
static bool intVal(Inst* i) { return i->ty != IT_VOID && !isFloatTy(i->ty) && !isVecTy(i->ty) && i->op != Op::Const; }
static bool takesReg(Inst* i) { return intVal(i) && i->op != Op::Slot && i->op != Op::Global && i->op != Op::Func; }

// up from each use to the definition, which dominates it (Boissinot, Brandner, Darte, Dupont de Dinechin and Rastello,
// "A Non-Iterative Data-Flow Algorithm for Computing Liveness Sets in Strict SSA Programs", APLAS 2011)
void liveValues(IRFunc* f, Vec<i32>& count) {
  ensureDominators(f);
  count.assign(f->blocks.n, 0);
  Vec<u32> last;  // by block: the value counted there last, its id and one
  last.assign(f->blocks.n, 0);
  Vec<Block*> work;
  // by value: the blocks where phis read it, from the side of the phis (one of many arguments has many users in one)
  struct Edge {
    Block* from;
    u32 next;
  };
  Vec<Edge> edges;
  Vec<u32> reads;
  edges.push(Edge{nullptr, 0});
  reads.assign(f->nextId, 0);
  for (Block* b : f->blocks)
    for (Inst* i : b->insts)
      for (u32 k = 0; !i->dead && i->op == Op::Phi && k < i->args.n; k++)
        if (takesReg(i->args[k])) {
          edges.push(Edge{b->preds[k], reads[i->args[k]->id]});
          reads[i->args[k]->id] = edges.n - 1;
        }
  for (Block* b : f->blocks)
    for (Inst* v : b->insts) {
      if (v->dead || !takesReg(v))
        continue;
      auto live = [&](Block* at) {
        if (at == b || last[at->id] == v->id + 1)
          return;
        last[at->id] = v->id + 1;
        count[at->id]++;
        work.push(at);
      };
      for (Inst* u : v->users)
        if (!u->dead && u->op != Op::DbgValue && u->op != Op::Phi)
          live(u->bb);
      for (u32 e = reads[v->id]; e; e = edges[e].next)
        live(edges[e].from);
      while (work.n) {
        Block* at = work.back();
        work.pop();
        for (Block* p : at->preds)
          live(p);
      }
    }
}

i32 loopValues(IRFunc* f, const Vec<Block*>& blocks, const Vec<u8>& in, i32 live, bool indexed) {
  static thread_local Vec<u32> seen;  // gen: a value of outside, gen + 1: one inside, else neither
  static thread_local Vec<i32> from, to, delta;
  static thread_local Vec<Inst*> vals;
  static thread_local u32 gen;
  if (seen.n < f->nextId)
    seen.resize(f->nextId);
  if ((gen += 2) == 0) {
    seen.fill(0);
    gen = 2;
  }
  from.resize(f->nextId);
  to.resize(f->nextId);
  auto foldedAddr = [&](Inst* x, Block* b) {
    if (!indexed || x->op != Op::Add || x->bb != b || x->ty != IT_W)
      return false;
    bool any = false;
    for (Inst* u : x->users) {
      if (u->dead || u->op == Op::DbgValue)
        continue;
      if (u->bb != b || u->args[0] != x || (u->op != Op::Load && (u->op != Op::Store || u->args[1] == x)))
        return false;
      any = true;
    }
    return any;
  };
  i32 inv = 0, most = 0;
  for (Block* b : blocks) {
    vals.clear();
    // positions count instructions, not debug markers: -g must not change them
    i32 n = 0;
    for (Inst* i : b->insts)
      n += i->op != Op::DbgValue;
    auto touch = [&](Inst* v, i32 s, i32 e) {
      if (seen[v->id] != gen + 1) {
        seen[v->id] = gen + 1;
        from[v->id] = s;
        to[v->id] = e;
        vals.push(v);
      }
      from[v->id] = s < from[v->id] ? s : from[v->id];
      to[v->id] = e > to[v->id] ? e : to[v->id];
    };
    auto use = [&](Inst* a, i32 k) {
      if (!intVal(a))
        return;
      if (!in[a->bb->id]) {
        if (seen[a->id] != gen) {
          inv++;
          live -= takesReg(a);  // of those at the header
        }
        seen[a->id] = gen;
      } else
        touch(a, a->bb == b ? k : 0, k);
    };
    i32 k = -1;
    for (Inst* i : b->insts) {
      if (i->op == Op::DbgValue)
        continue;
      k++;
      if (i->dead || foldedAddr(i, b))
        continue;
      if (i->op != Op::Phi)
        for (Inst* a : i->args) {
          if (foldedAddr(a, b))
            for (Inst* s : a->args)
              use(s, k);
          else
            use(a, k);
        }
      if (!intVal(i))
        continue;
      bool out = false;
      for (Inst* u : i->users)
        out |= !u->dead && u->op != Op::DbgValue && (u->bb != b || u->op == Op::Phi);
      touch(i, k, out ? n : k);
    }
    delta.assign((u32)n + 2, 0);
    for (Inst* v : vals) {
      seen[v->id] = 0;
      delta[(u32)from[v->id]]++;
      delta[(u32)(to[v->id] > from[v->id] ? to[v->id] : to[v->id] + 1)]--;
    }
    i32 now = 0;
    for (i32 k = 0; k <= n; k++) {
      now += delta[(u32)k];
      most = now > most ? now : most;
    }
  }
  trimVec(delta);
  trimVec(vals);
  return inv + most + (live > 0 ? live : 0);
}

// A value used where a way through a landing pad goes around its definition (a try
// inside an expression, a split entry) is stored there and loaded for each such use.
void demoteOverPads(const IRModule& m, IRFunc* f) {
  ensureDominators(f);
  auto at = [](Inst* u, u32 k) { return u->op == Op::Phi ? u->bb->preds[k] : u->bb; };
  auto around = [&](Inst* x, Inst* u) {
    for (u32 k = 0; k < u->args.n; k++)
      if (u->args[k] == x && !irDominates(f, x->bb, at(u, k)))
        return true;
    return false;
  };
  Vec<Inst*> vals, us;
  for (Block* b : f->blocks)
    for (Inst* x : b->insts) {
      bool need = false;
      for (u32 q = x->users.n; q-- > 0;) {
        Inst* u = x->users[q];
        if (u->op != Op::DbgValue)
          need = need || around(x, u);
        else if (around(x, u))
          dropArgs(u);
      }
      if (need)
        vals.push(x);
    }
  for (Inst* x : vals) {
    bool copy = x->op == Op::Const || x->op == Op::Slot || x->op == Op::Global || x->op == Op::Func;
    u32 slot = f->slots.n, size = isFloatTy(x->ty) ? floatBits(x->ty) / 8 : x->ty == IT_W ? m.wordBits / 8
                                                                        : x->ty == IT_I64 ? 8
                                                                                          : 4;
    us.clear();
    for (Inst* u : x->users)
      us.push(u);
    if (!copy) {
      f->slots.push(Slot{size, size});
      Block* b = x->bb;
      u32 j = 0;
      while (b->insts[j] != x)
        j++;
      for (j++; b->insts[j]->op == Op::Phi || b->insts[j]->op == Op::CallRes;)
        j++;
      Inst* s = f->emitAt(b, j, Op::Slot, IT_W, x->loc);
      s->imm = slot;
      f->emitAt(b, j + 1, Op::Store, IT_VOID, x->loc, s, x)->size = (u8)size;
    }
    for (Inst* u : us) {
      for (u32 k = 0; k < u->args.n; k++) {
        Block* b = at(u, k);
        if (u->args[k] != x || irDominates(f, x->bb, b))
          continue;
        u32 j = b->insts.n - 1;
        while (u->op != Op::Phi && b->insts[j] != u)
          j--;
        Inst* y = f->emitAt(b, j, copy ? x->op : Op::Slot, copy ? x->ty : (u8)IT_W, u->loc);
        y->imm = copy ? x->imm : slot;
        if (copy)
          irCopyMeta(y, x);
        else {
          y = f->emitAt(b, j + 1, Op::Load, x->ty, u->loc, y);
          y->size = (u8)size;
        }
        removeUser(x, u);
        u->args[k] = y;
        y->users.push(u);
      }
    }
  }
}

void irVerify(const IRModule& m, IRFunc* f, const char* stage) {
  auto isTerm = [](Op o) {
    return o == Op::Br || o == Op::CondBr || o == Op::Ret || o == Op::Switch || o == Op::JumpTable || o == Op::CountBr ||
           o == Op::PatchJmp;
  };
  auto fail = [&](const char* msg, const Block* b = nullptr, const Inst* i = nullptr) {
    if (i)
      fatal("verify-ir (%s) in '%s' B%u v%u (%s): %s", stage, S(f->name), b ? b->id : 0, i->id, opName(i->op), msg);
    if (b)
      fatal("verify-ir (%s) in '%s' B%u: %s", stage, S(f->name), b->id, msg);
    fatal("verify-ir (%s) in '%s': %s", stage, S(f->name), msg);
  };
  if (!f->blocks.n)
    fail("function has no blocks");
  u64 savedDomEpoch = f->domEpoch, savedRpoEpoch = f->rpoEpoch;
  ensureDominators(f);
  const Vec<Block*>& rpo = f->rpo;
  const Vec<i32>& order = f->domOrder;
  Vec<u32> pos;
  Vec<u8> inFunc;
  pos.assign(f->nextId, ~0u);
  inFunc.assign(f->nextId, 0);
  for (Block* b : rpo) {
    if (!b->insts.n || !isTerm(b->insts.back()->op))
      fail("block missing terminator", b);
    for (Block* s : b->succs) {
      u32 cs = 0, cp = 0;
      for (Block* x : b->succs)
        cs += x == s;
      for (Block* x : s->preds)
        cp += x == b;
      if (cs != cp)
        fail("CFG succ/pred mismatch", b);
    }
    bool sawNonPhi = false;
    for (u32 k = 0; k < b->insts.n; k++) {
      Inst* i = b->insts[k];
      if (i->dead)
        fail("dead instruction in block", b, i);
      if (i->bb != b)
        fail("Inst::bb mismatch", b, i);
      if (i->id >= f->nextId)
        fail("Inst::id out of range", b, i);
      if (inFunc[i->id])
        fail("duplicate Inst::id", b, i);
      inFunc[i->id] = 1;
      pos[i->id] = k;
      if (k + 1 < b->insts.n && isTerm(i->op))
        fail("terminator not at end of block", b, i);
      if (i->op == Op::Phi) {
        if (sawNonPhi)
          fail("phi after non-phi instruction", b, i);
        if (i->ty == IT_VOID)
          fail("void Phi", b, i);
        if (i->args.n != b->preds.n)
          fail("phi arg count does not match preds", b, i);
      } else
        sawNonPhi = true;
      if (i->ty > IT_VF16)
        fail("invalid IR type", b, i);
      if (i->op == Op::Const && (i->ty == IT_VOID || isVecTy(i->ty)))
        fail("invalid Const type", b, i);
      // The registers that bring the arguments are anyone's after it
      if (i->op == Op::Arg && b != f->blocks[0])
        fail("argument read outside of the entry block", b, i);
      if (i->op == Op::VLoad && (i->args.n != 2 || i->imm < 0))
        fail("malformed VLoad", b, i);
      if (i->op == Op::VStore) {
        u32 expect = (i->imm && i->aux != 4) ? (u32)i->imm + 2 : 3;
        if (i->imm < 0 || i->args.n != expect)
          fail("malformed VStore", b, i);
      }
      if ((i->op == Op::Slot || i->op == Op::SlotEnd) && (u64)i->imm >= f->slots.n)
        fail("slot index out of range", b, i);
      if (i->op == Op::Global) {
        if ((u64)i->imm >= m.globals.n)
          fail("global index out of range", b, i);
        const Global& g = m.globals[(u32)i->imm];
        if (g.sect != Global::NONE && g.tls != (g.sect == Global::TDATA || g.sect == Global::TBSS))
          fail("global tls/section mismatch", b, i);
      }
      if (i->op == Op::Alloca) {
        if (i->args.n != 1 || i->ty != IT_W || !i->args[0] || i->args[0]->ty != IT_W)
          fail("malformed Alloca", b, i);
        if (!f->hasAlloca)
          fail("Alloca without f->hasAlloca", b, i);
      } else if (i->op == Op::StackSave) {
        if (i->args.n != 0 || i->ty != IT_W)
          fail("malformed StackSave", b, i);
        if (!f->hasAlloca)
          fail("StackSave without f->hasAlloca", b, i);
      } else if (i->op == Op::StackRestore) {
        if (i->args.n != 1 || i->ty != IT_VOID || !i->args[0] || i->args[0]->ty != IT_W)
          fail("malformed StackRestore", b, i);
        if (!f->hasAlloca)
          fail("StackRestore without f->hasAlloca", b, i);
      }
      if ((i->op == Op::Func || i->op == Op::Call) && (u64)i->imm >= m.funcs.n)
        fail("function index out of range", b, i);
      if (i->op == Op::CallInd && (u64)i->imm >= m.sigs.n)
        fail("signature index out of range", b, i);
      if (i->op == Op::Arg && (u64)i->imm >= f->nparams)
        fail("arg index out of range", b, i);
      if (i->op == Op::Arg && b != f->blocks[0])
        fail("Arg outside of the entry block", b, i);
      if (i->op == Op::Asm && (u64)i->imm >= m.asms.n)
        fail("asm index out of range", b, i);
      if (isFence(i) && (u64)fenceKind(i) >= FENCE_KINDS)
        fail("unknown fence", b, i);
      if ((i->op == Op::FMin || i->op == Op::FMax) && (u64)i->imm >= FMM_COUNT)
        fail("invalid FMin/FMax mode", b, i);
      const bool binary = (i->op >= Op::Add && i->op <= Op::ShrA) || isCmp(i->op) || (i->op >= Op::FAdd && i->op <= Op::FDiv) ||
                          (i->op >= Op::FEq && i->op <= Op::FLe);
      if (binary && i->args.n != 2)
        fail("operation needs two operands", b, i);
      if (i->op == Op::FToI && (i->args.n != 1 || !i->args[0] || (!isFloatTy(i->args[0]->ty) && !isVecFloat(i->args[0]->ty))))
        fail("FToI operand must be float or float vector", b, i);
      if (i->op == Op::IToF && (i->args.n < 1 || i->args.n > 2 || !i->args[0] || isFloatTy(i->args[0]->ty) || isVecFloat(i->args[0]->ty)))
        fail("IToF operand must be integer or integer vector", b, i);
      if (i->op == Op::Br || i->op == Op::PatchJmp) {
        if (b->succs.n != 1 || !i->tgt[0] || b->succs[0] != i->tgt[0])
          fail("Br/PatchJmp succ/tgt mismatch", b, i);
      } else if (i->op == Op::CondBr) {
        if (i->args.n != 1 || !i->tgt[0] || !i->tgt[1])
          fail("malformed CondBr", b, i);
        if (b->succs.n == 2) {
          if (!((b->succs[0] == i->tgt[0] && b->succs[1] == i->tgt[1]) ||
                (b->succs[0] == i->tgt[1] && b->succs[1] == i->tgt[0])))
            fail("CondBr succ/tgt mismatch", b, i);
        } else if (b->succs.n == 1) {
          if (i->tgt[0] != i->tgt[1] || b->succs[0] != i->tgt[0])
            fail("CondBr succ/tgt mismatch", b, i);
        } else
          fail("CondBr succ count mismatch", b, i);
      } else if (i->op == Op::CountBr) {
        if (b->succs.n != 2 || !i->tgt[0] || !i->tgt[1] || b->succs[0] != i->tgt[0] || b->succs[1] != i->tgt[1])
          fail("CountBr succ/tgt mismatch", b, i);
      } else if (i->op == Op::Ret) {
        if (b->succs.n != 0)
          fail("Ret block has successors", b, i);
      } else if (i->op == Op::JumpTable) {
        if (!b->succs.n || i->args.n != 1)
          fail("malformed JumpTable", b, i);
      } else if (i->op == Op::Switch) {
        if (!i->args.n || b->succs.n != i->args.n)
          fail("switch succ/arg count mismatch", b, i);
        for (u32 a = 1; a < i->args.n; a++)
          if (!i->args[a] || i->args[a]->op != Op::Const)
            fail("switch case operand is not Const", b, i);
      }
    }
  }
  for (Block* b : rpo)
    for (Inst* i : b->insts) {
      for (u32 k = 0; k < i->args.n; k++) {
        Inst* a = i->args[k];
        if (!a)
          fail("null operand", b, i);
        if (a->dead)
          fail("operand is dead", b, i);
        if (!a->bb)
          fail("operand has null bb", b, i);
        bool predReach = i->op != Op::Phi || (b->preds[k]->id < order.n && order[b->preds[k]->id] >= 0);
        if (predReach) {
          if (a->id >= f->nextId || !inFunc[a->id])
            fail("operand not defined in reachable block", b, i);
          if (a->ty == IT_VOID)
            fail("operand has IT_VOID type", b, i);
          if (i->op == Op::Phi) {
            if (a->ty != i->ty)
              fail("phi operand type mismatch", b, i);
            if (!irDominates(f, a->bb, b->preds[k]))
              fail("phi operand does not dominate predecessor", b, i);
          } else {
            if (!irDominates(f, a->bb, b))
              fail("operand does not dominate use", b, i);
            if (a->bb == b && pos[a->id] >= pos[i->id])
              fail("operand defined at or after use in same block", b, i);
          }
        }
        u32 na = 0, nu = 0;
        for (Inst* x : i->args)
          na += x == a;
        for (Inst* u : a->users)
          nu += u == i;
        if (na != nu)
          fail("use-def mismatch between args and users", b, i);
      }
      for (Inst* u : i->users) {
        if (u->dead)
          fatal("verify-ir (%s) in '%s' B%u v%u (%s): dead user v%u (%s) still in users list", stage, S(f->name), b->id,
                i->id, opName(i->op), u->id, opName(u->op));
        if (u->bb && u->bb->id < order.n && order[u->bb->id] >= 0) {
          bool found = false;
          for (Inst* x : u->args)
            found |= x == i;
          if (!found)
            fail("user does not reference definition in args", b, i);
        }
      }
    }
  f->domEpoch = savedDomEpoch;
  f->rpoEpoch = savedRpoEpoch;
  (void)m;
}

bool sameCallSig(const CallSig& a, const CallSig& b) {
  if (a.argStack != b.argStack || a.pop != b.pop || a.variadic != b.variadic || a.cc != b.cc || a.locs.n != b.locs.n ||
      a.rets.n != b.rets.n || a.retTy.n != b.retTy.n || a.locFirst.n != b.locFirst.n)
    return false;
  for (u32 k = 0; k < a.locs.n; k++)
    if (a.locs[k] != b.locs[k])
      return false;
  for (u32 k = 0; k < a.rets.n; k++)
    if (a.rets[k] != b.rets[k])
      return false;
  for (u32 k = 0; k < a.retTy.n; k++)
    if (a.retTy[k] != b.retTy[k])
      return false;
  for (u32 k = 0; k < a.locFirst.n; k++)
    if (a.locFirst[k] != b.locFirst[k])
      return false;
  return true;
}
