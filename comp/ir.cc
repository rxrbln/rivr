// rivr - SSA IR utilities: use lists, cleanup, printing
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "fold.h"

static const char* opNames[] = {
    "const",
    "arg",
    "slot",
    "global",
    "func",
    "add",
    "sub",
    "mul",
    "divs",
    "divu",
    "rems",
    "remu",
    "and",
    "or",
    "xor",
    "shl",
    "shrl",
    "shra",
    "rotl",
    "rotr",
    "neg",
    "not",
    "bswap",
    "clz",
    "uaddsat",
    "abs",
    "smin",
    "smax",
    "umin",
    "umax",
    "eq",
    "ne",
    "lts",
    "les",
    "ltu",
    "leu",
    "sext",
    "zext",
    "load",
    "store",
    "phi",
    "call",
    "syscall",
    "callind",
    "br",
    "condbr",
    "ret",
    "switch",
    "jumptable",
    "countset",
    "countbr",
    "fadd",
    "fsub",
    "fmul",
    "fdiv",
    "fneg",
    "feq",
    "fne",
    "flt",
    "fle",
    "itof",
    "ftoi",
    "fconv",
    "fsqrt",
    "fabs",
    "fmin",
    "fmax",
    "fma",
    "fround",
    "bitcast",
    "ext64",
    "trunc64",
    "mulhu",
    "select",
    "callres",
    "dbg",
    "vlen",
    "vload",
    "vstore",
    "vsplat",
    "vall",
    "vfirst",
    "vloaded",
    "vlanes",
    "vred",
    "vdot",
    "viota",
    "valignctl",
    "vrealign",
    "vunpack",
    "vperm",
    "vpack",
    "vswap",
    "prefetch",
    "vfield",
    "build_error",
    "sp",
    "pc",
    "bsp",
    "slotend",
    "addc",
    "subc",
};

static_assert(countof(opNames) == (u32)Op::SubC + 1, "opNames out of sync with Op");

const char* opName(Op o) { return opNames[(int)o]; }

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
  default: return "?";
  }
}

bool isPure(Op o) {
  switch (o) {
  // VLen sets the lanes of the following vector operations
  case Op::Store:
  case Op::Call:
  case Op::CallInd:
  case Op::Syscall:
  case Op::Br:
  case Op::CondBr:
  case Op::Ret:
  case Op::DbgValue:
  case Op::Switch:
  case Op::JumpTable:
  case Op::CountSet:
  case Op::CountBr:
  case Op::VLen:
  case Op::VStore:
  case Op::VLoaded:
  case Op::Prefetch:
  case Op::BuildError:
  case Op::SlotEnd:
  case Op::Bsp:
    return false;
  default: return true;
  }
}

// whether x's arithmetic (no loads, they read stored addresses, which have
// escaped already) may contain the address of a slot or global: a walk over
// operands with a visited set (phis form cycles), within a budget
static bool hasAddress(Inst* x) {
  const u32 BUDGET = 256;
  Vec<Inst*> work, seen;
  work.push(x);
  while (work.n) {
    Inst* v = work.back();
    work.pop();
    if (v->op == Op::Slot || v->op == Op::Global)
      return true;
    if (v->op == Op::Const || v->op == Op::Load || v->op == Op::Arg || isCall(v->op) || v->op == Op::Func)
      continue;
    bool dup = false;
    for (Inst* s2 : seen)
      dup |= s2 == v;
    if (dup)
      continue;
    if (seen.n >= BUDGET)
      return true;
    seen.push(v);
    for (Inst* a : v->args)
      work.push(a);
  }
  return false;
}

bool addressEscapes(Inst* x, Vec<Inst*>* uses) {
  Vec<Inst*> work;
  work.push(x);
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
      case Op::Eq:
      case Op::Ne:
      case Op::LtS:
      case Op::LeS:
      case Op::LtU:
      case Op::LeU:
        break;
      // volatile accesses: memory others (devices) may access as well
      case Op::Load:
      case Op::VLoad:
        if ((u->args[0] != v || u->vol) && escape(u))
          return true;
        break;
      case Op::Store:
      case Op::VStore:
        if ((u->args[0] != v || u->args[1] == v || u->vol) && escape(u))
          return true;
        break;
      // within the object: plus or minus an integer free of addresses
      // (where addrObject finds the object, else disambiguation could not)
      case Op::Add:
      case Op::Sub: {
        Inst* other = u->args[0] == v ? u->args[1] : u->args[0];
        if (u->args[0] == u->args[1] || (u->op == Op::Sub && u->args[1] == v) || hasAddress(other) || addrObject(u) != x) {
          if (escape(u))
            return true;
          break;
        }
        work.push(u);
        break;
      }
      default:
        if (escape(u))
          return true;
      }
    }
  }
  return esc;
}

void escapeAnalysis(IRModule& m, bool program) {
  m.escapes.resize(m.globals.n);
  for (u32 g = 0; g < m.globals.n; g++)
    m.escapes[g] = !program && m.globals[g].exported;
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

static Inst* addrObjectRec(Inst* a, u32 d, u32& budget) {
  for (; d < 16 && budget; d++) {
    budget--;
    if (a->op == Op::Slot || a->op == Op::Global)
      return a;
    // pointer minus integer (not pointer minus pointer)
    if (a->op == Op::Sub) {
      if (hasAddress(a->args[1]))
        return nullptr;
      a = a->args[0];
      continue;
    }
    if (a->op != Op::Add || a->args[0] == a->args[1])
      return nullptr;
    if (a->args[1]->op == Op::Const) {
      a = a->args[0];
      continue;
    }
    if (a->args[0]->op == Op::Const) {
      a = a->args[1];
      continue;
    }
    // pointer plus integer: at most one operand carries an address
    Inst* l = addrObjectRec(a->args[0], d + 1, budget);
    Inst* r = addrObjectRec(a->args[1], d + 1, budget);
    if (l && r)
      return nullptr;
    return l ? l : r;
  }
  return nullptr;
}

Inst* addrObject(Inst* a) {
  u32 budget = 64;
  return addrObjectRec(a, 0, budget);
}

Inst* addrBase(Inst* a, i64& off) {
  off = 0;
  while (a->op == Op::Add && a->args[1]->op == Op::Const) {
    off += a->args[1]->imm;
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

u64 irEpoch = 1;

void addArg(Inst* i, Inst* a) {
  irEpoch++;
  i->args.push(a);
  a->users.push(i);
}

void removeUser(Inst* v, Inst* user) {
  irEpoch++;
  for (u32 k = 0; k < v->users.n; k++)
    if (v->users[k] == user) {
      if (user->op == Op::DbgValue) {
        v->users.erase(k);
        return;
      }
      // swap with the last non-DbgValue user so -g never changes user order
      u32 last = v->users.n;
      while (last > k + 1 && v->users[last - 1]->op == Op::DbgValue)
        last--;
      v->users[k] = v->users[last - 1];
      if (last == v->users.n)
        v->users.pop();
      else
        v->users.erase(last - 1);
      return;
    }
}

void replaceAllUses(Inst* old, Inst* nw) {
  if (old == nw)
    return;
  irEpoch++;
  for (Inst* u : old->users)
    for (Inst*& a : u->args)
      if (a == old) {
        a = nw;
        nw->users.push(u);
      }
  old->users.clear();
}

Block* splitEdges(IRModule& M, IRFunc* f, Block* b, const Vec<u32>& ks, Block* after, Loc loc) {
  f->cfgEpoch++;
  Block* d = M.A.make<Block>();
  d->id = f->blocks.n;
  d->sealed = d->reachable = true;
  u32 at = f->blocks.n;
  while (after && f->blocks[at - 1] != after)
    at--;
  f->blocks.insert(at, d);
  auto make = [&](Op op, u8 ty, Loc l) {
    Inst* i = M.A.make<Inst>();
    i->op = op;
    i->ty = ty;
    i->id = f->nextId++;
    i->bb = d;
    i->loc = l;
    d->insts.push(i);
    return i;
  };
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

void killInst(Inst* i) {
  irEpoch++;
  for (Inst* a : i->args)
    removeUser(a, i);
  i->args.clear();
  i->dead = true;
}

// Block::reachable from the entry
static void markReachable(IRFunc* f) {
  for (Block* b : f->blocks)
    b->reachable = false;
  static Vec<Block*> work;
  work.clear();
  f->blocks[0]->reachable = true;
  work.push(f->blocks[0]);
  while (work.n) {
    Block* b = work.back();
    work.pop();
    for (Block* s : b->succs)
      if (!s->reachable) {
        s->reachable = true;
        work.push(s);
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

void irCleanup(IRFunc* f) {
  bool cfgSame = f->cleanCfgEpoch == f->cfgEpoch && f->cleanBlocks == f->blocks.n;
  if (cfgSame && f->cleanEpoch == irEpoch && f->cleanNext == f->nextId)
    return;
  if (!cfgSame) {
    // reachability from entry (also of edges passes change directly)
    markReachable(f);
    bool all = true;
    for (Block* b : f->blocks)
      all &= b->reachable;
    if (all && f->cleanEpoch == irEpoch && f->cleanBlocks == f->blocks.n && f->cleanNext == f->nextId) {
      f->cleanCfgEpoch = f->cfgEpoch;
      return;
    }
    if (!all) {
      for (Block* b : f->blocks) {
        if (b->reachable)
          continue;
        for (Block* s : b->succs)
          if (s->reachable)
            removePred(s, b);
        for (Inst* i : b->insts)
          killInst(i);
      }
      u32 nb = 0;
      for (Block* b : f->blocks)
        if (b->reachable)
          f->blocks[nb++] = b;
      f->blocks.resize(nb);
      f->cfgEpoch++;
    }
  }

  // phis made trivial by removed predecessors
  for (bool changed = true; changed;) {
    changed = false;
    for (Block* b : f->blocks)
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
        if (!trivial || !same)
          continue;
        killInst(i);
        replaceAllUses(i, same);
        changed = true;
      }
  }

  // dead code elimination: live is what effects and terminators read,
  // transitively (mark and sweep), which also removes cycles of phis and
  // their steps (an induction variable a counted loop no longer tests)
  static Vec<Inst*> wl;
  wl.clear();
  static Vec<u8> live;
  live.resize(f->nextId);
  live.fill(0);
  for (Block* b : f->blocks)
    for (Inst* i : b->insts)
      if (!i->dead && i->op != Op::DbgValue && i->op != Op::SlotEnd && !isPure(i)) {
        live[i->id] = 1;
        wl.push(i);
      }
  while (wl.n) {
    Inst* i = wl.back();
    wl.pop();
    for (Inst* a : i->args)
      if (!a->dead && !live[a->id]) {
        live[a->id] = 1;
        wl.push(a);
      }
  }
  // the end of a slot stays while its address is used
  if (f->slots.n) {
    static Vec<u8> used;
    used.resize(f->slots.n);
    used.fill(0);
    for (Block* b : f->blocks)
      for (Inst* i : b->insts)
        if (!i->dead && i->op == Op::Slot && live[i->id])
          used[(u32)i->imm] = 1;
    for (Block* b : f->blocks)
      for (Inst* i : b->insts)
        if (!i->dead && i->op == Op::SlotEnd && used[(u32)i->imm])
          live[i->id] = 1;
  }
  // debug markers of a dead value say the variable is unavailable
  for (Block* b : f->blocks)
    for (Inst* i : b->insts) {
      if (i->dead || live[i->id] || i->op == Op::DbgValue)
        continue;
      for (Inst* u : i->users)
        if (u->op == Op::DbgValue) {
          for (Inst* a : u->args)
            if (a != i)
              removeUser(a, u);
          u->args.clear();
        }
      i->users.clear();
      for (Inst* a : i->args)
        removeUser(a, i);
      i->args.clear();
      i->dead = true;
    }

  // compact and renumber
  bool changed = false;
  u32 id = 0, bid = 0;
  for (Block* b : f->blocks) {
    if (!cfgSame)
      b->id = bid++;
    u32 k = 0;
    for (Inst* i : b->insts)
      if (!i->dead) {
        if (i->id != id) {
          i->id = id;
          changed = true;
        }
        id++;
        b->insts[k++] = i;
      } else {
        changed = true;
      }
    b->insts.resize(k);
  }
  if (f->nextId != id) {
    f->nextId = id;
    changed = true;
  }
  if (changed)
    irEpoch++;
  f->cleanEpoch = irEpoch;
  f->cleanCfgEpoch = f->cfgEpoch;
  f->cleanBlocks = f->blocks.n;
  f->cleanNext = f->nextId;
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
        case Op::VUnpack:
        case Op::VField: fprintf(out, "%lld.%c", (long long)i->imm, i->sign ? 's' : 'u'); break;
        case Op::FMA:
          if (i->aux)
            fprintf(out, ".madd");
          break;
        case Op::Arg:
          fprintf(out, " %lld", (long long)i->imm);
          if (i->aux)
            fprintf(out, ".w%u", i->aux - 1);
          break;
        case Op::Slot:
        case Op::SlotEnd: fprintf(out, " slot%lld", (long long)i->imm); break;
        case Op::Global: fprintf(out, " %s", S(m.globals[i->imm].name)); break;
        case Op::SExt:
        case Op::ZExt:
        case Op::RotL:
        case Op::RotR:
        case Op::Bswap:
        case Op::Clz:
        case Op::UAddSat:
        case Op::VLen:
        case Op::VLoaded:
        case Op::VLanes:
        case Op::VRed:
        case Op::FRound:
        case Op::Prefetch: fprintf(out, "%lld", (long long)i->imm); break;
        case Op::Eq:
        case Op::Ne:
        case Op::LtS:
        case Op::LeS:
        case Op::LtU:
        case Op::LeU:
          if (i->imm)
            fprintf(out, "%lld", (long long)i->imm);
          break;
        case Op::Load: fprintf(out, "%c%u%s", i->sign ? 's' : 'u', i->size * 8, i->vol ? " volatile" : ""); break;
        case Op::Store: fprintf(out, "%u%s", i->size * 8, i->vol ? " volatile" : ""); break;
        case Op::Call:
        case Op::Func: fprintf(out, " %s", S(m.funcs[i->imm]->name)); break;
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
        fputc('\n', out);
      }
    }
    fprintf(out, "}\n\n");
  }
}

static void postorder(Block* b, Vec<u8>& seen, Vec<Block*>& out) {
  // explicit stack, deep CFGs must not overflow the native stack
  static Vec<std::pair<Block*, u32>> st;
  st.clear();
  st.push(std::make_pair(b, 0u));
  seen[b->id] = 1;
  while (st.n) {
    auto& top = st.back();
    if (top.second < top.first->succs.n) {
      Block* s = top.first->succs[top.second++];
      if (!seen[s->id]) {
        seen[s->id] = 1;
        st.push(std::make_pair(s, 0u));
      }
    } else {
      out.push(top.first);
      st.pop();
    }
  }
}

const Vec<Block*>& irRPO(IRFunc* f) {
  if (f->rpoEpoch == f->cfgEpoch && f->rpoBlocks == f->blocks.n && f->rpo.n)
    return f->rpo;
  u32 n = 0;
  for (Block* b : f->blocks)
    n = b->id >= n ? b->id + 1 : n;
  static Vec<u8> seen;
  seen.resize(n);
  seen.fill(0);
  static Vec<Block*> po;
  po.clear();
  postorder(f->blocks[0], seen, po);
  f->rpo.clear();
  for (u32 k = po.n; k-- > 0;)
    f->rpo.push(po[k]);
  f->rpoEpoch = f->cfgEpoch;
  f->rpoBlocks = f->blocks.n;
  return f->rpo;
}

void reversePostorder(IRFunc* f, Vec<Block*>& rpo) {
  const Vec<Block*>& cached = irRPO(f);
  rpo.clear();
  for (Block* b : cached)
    rpo.push(b);
}

// Cooper, Harvey, Kennedy: "A Simple, Fast Dominance Algorithm"
void dominatorTree(IRFunc* f, Vec<Block*>& rpo, Vec<i32>& order, Vec<i32>& idom) {
  u32 nb = f->blocks.n;
  for (u32 k = 0; k < nb; k++)
    f->blocks[k]->id = k;
  const Vec<Block*>& cached = irRPO(f);
  rpo.clear();
  for (Block* b : cached)
    rpo.push(b);
  order.resize(nb);
  order.fill(-1);
  for (u32 k = 0; k < rpo.n; k++)
    order[rpo[k]->id] = (i32)k;
  idom.resize(nb);
  idom.fill(-1);
  idom[0] = 0;
  for (bool again = true; again;) {
    again = false;
    for (u32 k = 1; k < rpo.n; k++) {
      Block* b = rpo[k];
      i32 nd = -1;
      for (Block* p : b->preds) {
        if (idom[p->id] < 0)
          continue;
        if (nd < 0) {
          nd = (i32)p->id;
          continue;
        }
        i32 x = (i32)p->id, y = nd;
        while (x != y) {
          while (order[x] > order[y])
            x = idom[x];
          while (order[y] > order[x])
            y = idom[y];
        }
        nd = x;
      }
      if (nd >= 0 && idom[b->id] != nd) {
        idom[b->id] = nd;
        again = true;
      }
    }
  }
}

bool irDominates(const Vec<i32>& idom, Block* a, Block* b) {
  for (i32 x = (i32)b->id; x >= 0; x = idom[(u32)x]) {
    if (x == (i32)a->id)
      return true;
    if (!x)
      break;
  }
  return false;
}

void irLoopBody(IRFunc* f, Block* header, Block* latch, Vec<u8>& in, Vec<Block*>* body, const Vec<Block*>* rpo) {
  in.resize(f->blocks.n);
  in.fill(0);
  in[header->id] = in[latch->id] = 1;
  Vec<Block*> work;
  if (latch != header)
    work.push(latch);
  while (work.n) {
    Block* b = work.back();
    work.pop();
    for (Block* p : b->preds)
      if (!in[p->id]) {
        in[p->id] = 1;
        work.push(p);
      }
  }
  if (body) {
    body->clear();
    if (rpo) {
      for (Block* b : *rpo)
        if (in[b->id])
          body->push(b);
    } else {
      for (Block* b : f->blocks)
        if (in[b->id])
          body->push(b);
    }
  }
}

void moveEdge(IRFunc* f, Block* p, Block* from, Block* to) {
  irEpoch++;
  f->cfgEpoch++;
  for (u32 k = 0; k < from->preds.n; k++) {
    if (from->preds[k] != p)
      continue;
    from->preds.erase(k);
    for (Inst* i : from->insts) {
      if (i->op != Op::Phi || i->dead)
        continue;
      removeUser(i->args[k], i);
      i->args.erase(k);
    }
    break;
  }
  for (Block*& s : p->succs)
    if (s == from) {
      s = to;
      break;
    }
  if (Inst* t = p->term())
    for (u32 q = 0; q < countof(t->tgt); q++)
      if (t->tgt[q] == from) {
        t->tgt[q] = to;
        break;
      }
  to->preds.push(p);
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
  if (t->op == Op::JumpTable)
    return v >= 0 && (u64)v < t->bb->succs.n ? t->bb->succs[(u32)v] : nullptr;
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

// the integer registers a loop takes (MaxLive, as GCC's ivopts weighs
// register pressure): the invariants it reads, and the most values of the
// loop live at once in one block (a value of another block from the
// block's start, one used in another block to its end)
static bool intVal(Inst* i) { return i->ty != IT_VOID && !isFloatTy(i->ty) && !isVecTy(i->ty) && i->op != Op::Const; }
i32 loopValues(IRFunc* f, const Vec<u8>& in, bool indexed) {
  Vec<u8> seen;
  Vec<i32> from, to, delta;
  Vec<Inst*> vals;
  seen.resize(f->nextId);
  seen.fill(0);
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
  for (Block* b : f->blocks) {
    if (!in[b->id])
      continue;
    vals.clear();
    i32 n = (i32)b->insts.n;
    auto touch = [&](Inst* v, i32 s, i32 e) {
      if (seen[v->id] != 2) {
        seen[v->id] = 2;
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
      if (!in[a->bb->id])
        inv += !seen[a->id] ? (seen[a->id] = 1) : 0;
      else
        touch(a, a->bb == b ? k : 0, k);
    };
    for (i32 k = 0; k < n; k++) {
      Inst* i = b->insts[(u32)k];
      if (i->dead || i->op == Op::DbgValue || foldedAddr(i, b))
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
    delta.resize((u32)n + 2);
    delta.fill(0);
    for (Inst* v : vals) {
      seen[v->id] = 0;
      delta[(u32)from[v->id]]++;
      delta[(u32)(to[v->id] > from[v->id] ? to[v->id] : to[v->id] + 1)]--;
    }
    i32 live = 0;
    for (i32 k = 0; k <= n; k++) {
      live += delta[(u32)k];
      most = live > most ? live : most;
    }
  }
  return inv + most;
}

void irVerify(const IRModule& m, IRFunc* f, const char* stage) {
  auto isTerm = [](Op o) {
    return o == Op::Br || o == Op::CondBr || o == Op::Ret || o == Op::Switch || o == Op::JumpTable || o == Op::CountBr;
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
  Vec<Block*> rpo;
  Vec<i32> order, idom;
  dominatorTree(f, rpo, order, idom);
  Vec<u32> pos;
  Vec<u8> inFunc;
  pos.resize(f->nextId);
  pos.fill(~0u);
  inFunc.resize(f->nextId);
  inFunc.fill(0);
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
        if (i->args.n != b->preds.n)
          fail("phi arg count does not match preds", b, i);
      } else
        sawNonPhi = true;
      if (i->ty > IT_VF16)
        fail("invalid IR type", b, i);
      if (i->op == Op::Const && isVecTy(i->ty))
        fail("vector-typed Const", b, i);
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
            if (!irDominates(idom, a->bb, b->preds[k]))
              fail("phi operand does not dominate predecessor", b, i);
          } else {
            if (!irDominates(idom, a->bb, b))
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
  (void)m;
}
