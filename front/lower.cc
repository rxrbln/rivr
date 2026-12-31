// rivr - lowering of the core language AST to SSA IR
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// SSA is built directly (Braun et al., "Simple and Efficient Construction of
// Static Single Assignment Form"); address-taken variables and arrays live
// in stack slots.
#include "ast.h"
#include "ir.h"
#include "simplify.h"
#include "abi.h"
#include "evalinit.h"
#include "consteval.h"
#include "real.h"
#include "codegen/target.h"

static constexpr u32 MAX_CLASSIFIED = 128;  // eight vectors (ELFv2)
// scalar fields of an aggregate at their offsets, overlapping in unions;
// depth 1 are its own fields, in marks those within arrays (1), unions (2), a
// _Complex member (4) and packed records (8)
static void abiLeaves(Type* t, u8 cc, u32 base, AbiArg& a, u32 depth = 0, u8 in = 0) {
  Vec<AbiLeaf>& out = a.leaves;
  bool own = depth == 1;
  if (t->kind == Type::Struct)
    a.zeros = std::max(a.zeros, t->sd->zeros);
  // an array of one element has its mode, which SH-4 has none for where it is aligned less
  if (depth && (t->kind == Type::Struct || t->kind == Type::Array))
    a.modeless |= (t->size() > 4 ? t->size() < 8 : t->size() == 3) || (cc == CC_SH4 && t->kind == Type::Array && t->len == 1 && (t->elem->kind == Type::Struct || t->elem->kind == Type::Array) && t->align() < std::min(t->size(), (u64)4));
  switch (t->kind) {
  case Type::Struct:
    if (t->sd->lanes && passesVectors(cc) && (cc != CC_SYSV_X64 || t->size() >= 8)) {
      // AMD64: as GCC and clang, a vector of one double in memory; AAPCS: vectors of 8 and 16 bytes, ELFv2: of 16
      const Type* e = t->sd->fields[0].ty->elem;
      const bool no = cc == CC_AAPCS64 || cc == CC_AAPCS32 ? t->size() != 8 && t->size() != 16 : cc == CC_ELFV2 ? t->size() != 16
                                                                                                                : cc == CC_SYSV_X64 && t->size() == 8 && e->isFloat() && e->bits == 64;
      out.push(AbiLeaf{base, (u8)std::min(t->size(), (u64)128), no ? (u8)AK_MEMORY : (u8)AK_VEC, !depth, in});
      break;
    }
    a.unions |= t->sd->isUnion;
    for (Field& fl : t->sd->fields) {
      if (base + fl.off >= MAX_CLASSIFIED && !a.multi)
        break;
      const u32 n = out.n;
      abiLeaves(fl.ty, cc, base + (u32)fl.off, a, depth + 1, in | (t->sd->isUnion ? 2 : 0) | (t->sd->complex && depth ? 4 : 0) | (t->sd->packed ? 8 : 0));
      a.empties |= !depth && out.n == n;
      if (fl.begins != 1)
        out.back().begins = fl.begins;
    }
    break;
  case Type::Array:
    for (u64 k = 0; k < t->len && (a.multi || base + k * t->elem->size() < MAX_CLASSIFIED); k++)
      abiLeaves(t->elem, cc, base + (u32)(k * t->elem->size()), a, depth + 1, in | 1);
    break;
  // f16 passes as its bits (no C ABI for _Float16 yet), the two doubles of
  // PowerPC and the registers of SPARC V9 as such
  case Type::Float:
    if (t->bits > 64 && (cc == CC_ELFV2 || cc == CC_PPC32 || cc == CC_SPARC64)) {
      out.push(AbiLeaf{base, 8, AK_FLOAT, own, in});
      out.push(AbiLeaf{base + 8, 8, AK_FLOAT, own, in});
      break;
    }
    out.push(AbiLeaf{base, (u8)(t->bits / 8), t->bits == 16 ? (u8)AK_UINT : (u8)AK_FLOAT, own, in});
    break;
  case Type::Int: out.push(AbiLeaf{base, (u8)(t->bits / 8), t->sign ? (u8)AK_INT : (u8)AK_UINT, own, in}); break;
  case Type::Bool: out.push(AbiLeaf{base, 1, AK_UINT, own, in}); break;
  case Type::Ptr:
  case Type::Fn: out.push(AbiLeaf{base, (u8)types.ptrBytes, AK_PTR, own, in}); break;
  default: break;
  }
}
static bool wideVectors(const Type* t) {
  while (t->kind == Type::Array)
    t = t->elem;
  if (t->kind != Type::Struct)
    return false;
  bool any = t->sd->lanes && t->size() >= 16;
  for (const Field& f : t->sd->fields)
    any = any || wideVectors(f.ty);
  return any;
}
// an aggregate as the conventions classify it: up to MAX_CLASSIFIED bytes by its fields,
// MIPS n64 the first eight doublewords of any
void abiAggregate(Type* t, u8 cc, AbiArg& a) {
  a.size = (u32)t->size();
  a.align = cc == CC_ELFV2 && t->sd->wide ? 8 : (u32)t->align();  // no aggregate there
  a.natAlign = t->sd->natAlign ? t->sd->natAlign : a.align;
  a.multi = t->sd->multi;
  a.complex = t->sd->complex;
  a.nonTrivial = t->sd->nonTrivial;
  a.vectors = cc == CC_I386 && a.align >= 16 && wideVectors(t);
  a.raised = cc == CC_I386 && a.align > 4 && (t->sd->reqAlign > 4 || a.align > t->sd->align);
  if (a.size <= MAX_CLASSIFIED || a.multi || cc == CC_N64 || t->sd->lanes)
    abiLeaves(t->sd->variadic ? t->sd->fields[0].ty : t, cc, 0, a);
  // ELFv2: up to eight vectors are in vector registers or aligned as those, packed ones, too
  if (cc == CC_ELFV2 && a.leaves.n && a.size <= MAX_CLASSIFIED && a.size % 16 == 0 && !(a.leaves.n == 1 && a.leaves[0].field)) {
    bool all = true;
    for (const AbiLeaf& l : a.leaves)
      all &= l.kind == AK_VEC;
    if (all)
      a.align = std::max(a.align, 16u);
  }
}

namespace {

struct Lower {
  IRModule& M;
  Module& mod;
  Func* fn = nullptr;
  IRFunc* f = nullptr;
  Block* cur = nullptr;
  Loc curLoc;  // statement being lowered, stamped on new instructions
  u32 nvars = 0;
  Vec<u8> varTy;  // IR type of each SSA variable
  Vec<u32> slotOf;
  // loop is the While (null for a switch, which continue passes), head where continue goes
  // defers, scoped: the deferred statements and scoped slots when the loop was entered
  struct LoopCtx {
    Block* head;
    Block* exit;
    Stmt* loop;
    u32 defers, scoped, scopedVars, tempDtors;
  };
  Vec<LoopCtx> loops;
  // deferred statements of the enclosing blocks, innermost last
  Vec<Stmt*> defers;
  // destructors of anonymous temporaries created in the current full expression
  struct TempDtor {
    Func* dtor;
    Inst* ptr;
    u32 defers;    // deferred statements pending when it was made
    u32 flag = 0;  // SSA var id (with landing pads: slot) + 1 for guarded dtor (0 = unguarded)
    bool hasEhScope = false;
    bool arg = false;  // a by-value argument, the callee's from the call on
  };
  Vec<TempDtor> tempDtors;
  // who ends the temporaries of a statement: itself, the full expression around
  // the block whose value it is (TAIL), or that of every statement of a block
  // the front end made of a single expression (JOINED)
  enum TempEnd : u8 { OWN,
                      TAIL,
                      JOINED };
  TempEnd tempEnd = OWN;
  Vec<Inst*> callBuf, phiWork;
  RIVR_NOINLINE void emitDtor(const TempDtor& td) {
    if (cur->term())
      return;
    auto fire = [&]() {
      Inst* p = td.ptr;
      if (p->op == Op::Slot)
        p = slotAt((u32)p->imm);
      else if (p->op == Op::Global)
        p = vnEmit(Op::Global, nullptr, nullptr, IT_W, p->imm);
      Inst* c = emit(Op::Call, p);
      c->imm = idOf(td.dtor);
      c->ty = IT_VOID;
      memSync();
      mem.clear();
    };
    if (!td.flag) {
      fire();
      return;
    }
    Inst* fl = f->hasEh ? emit(Op::Load, slotAt(td.flag - 1)) : readVar(td.flag - 1, cur);
    if (f->hasEh)
      fl->size = 4;
    if (fl->op == Op::Const) {
      if (fl->imm)
        fire();
      return;
    }
    Block* e0 = cur;
    u32 d0 = defs;
    Block *run = newBlock(false), *skip = newBlock(false);
    condbr(fl, run, skip);
    seal(run);
    cur = run;
    fire();
    br(skip);
    region(e0, d0, skip);
    seal(skip);
    cur = skip;
  }
  RIVR_NOINLINE void popTempEhScope(TempDtor& td) {
    if (td.hasEhScope && ehScopes.n && ehScopes.back().isTemp) {
      ehScopes.pop();
      u16 op = ehScopes.n ? ehScopes.back().padIdx : 0;
      u16 oa = ehScopes.n ? ehScopes.back().action : 0;
      setEhState(op, oa);
      td.hasEhScope = false;
    }
  }
  // a landing pad, which keeps the exception and goes on to disp, the current
  // block then
  u16 landingPad(Block*& disp) {
    curEhPad = curEhAction = 0;
    cur = newBlock(true);
    disp = newBlock(false);
    u16 padIdx = regEhPad(cur);
    Inst *ep = emit(Op::EhPtr), *es = emit(Op::EhSel);
    emit(Op::Store, slotAt(ehPtrSlot), ep)->size = M.wordBits / 8;
    emit(Op::Store, slotAt(ehSelSlot), es)->size = M.wordBits / 8;
    br(disp);
    cur = disp;
    return padIdx;
  }
  // from here on cleanup() runs when an exception passes
  template <class F>
  void cleanupScope(u32 deferIdx, bool isTemp, F cleanup) {
    u16 outerPad = curEhPad, outerAct = curEhAction;
    Block* outerDisp = ehScopes.n ? ehScopes.back().dispatch : nullptr;
    u16 act = outerAct ? addEhAction(0, outerAct) : 0;
    Block *savedCur = cur, *disp;
    u16 padIdx = landingPad(disp);
    inEhCleanup = true;
    cleanup();
    inEhCleanup = false;
    if (!cur->term())
      emitEhResume(outerDisp);
    seal(disp);
    cur = savedCur;
    curEhPad = outerPad;
    curEhAction = outerAct;
    ehScopes.push(EhScope{disp, act, padIdx, deferIdx, isTemp});
    setEhState(padIdx, act);
  }
  // destroyed when an exception leaves the full expression
  RIVR_NOINLINE void protectTemp(TempDtor& td) {
    if (f->hasEh && !inEhCleanup && !cur->term() && td.ptr->op == Op::Slot && ehPtrSlot != ~0u) {
      cleanupScope(~0u, true, [&] { emitDtor(td); });
      td.hasEhScope = true;
    }
  }
  void pushTempDtor(Func* dtor, Inst* ptr) {
    TempDtor td{dtor, ptr, defers.n};
    protectTemp(td);
    tempDtors.push(td);
  }
  // the temporaries above 'from' exist only on this path from pre, where
  // others meet it: each gets a flag its destructor tests, also in the landing
  // pad that protectTemps gives it behind the join
  RIVR_NOINLINE void flagTemps(u32 from, Block* pre, Inst* zero) {
    for (u32 k = tempDtors.n; k-- > from;)
      popTempEhScope(tempDtors[k]);
    auto set = [&](Block* b, u32 at, u32 slot, i64 v) {
      Inst *s = f->emitAt(b, at, Op::Slot), *c = f->emitAt(b, at + 1, Op::Const);
      s->imm = slot;
      c->imm = v;
      f->emitAt(b, at + 2, Op::Store, IT_VOID, curLoc, s, c)->size = 4;
    };
    for (u32 k = from; k < tempDtors.n; k++) {
      TempDtor& td = tempDtors[k];
      if (f->hasEh) {
        if (!td.flag) {
          td.flag = addSlot(4, 4) + 1;
          if (!cur->term())
            set(cur, cur->insts.n, td.flag - 1, 1);
        }
        set(pre, pre->insts.n - 1, td.flag - 1, 0);
        continue;
      }
      if (!td.flag) {
        td.flag = newTemp(IT_W) + 1;
        writeVar(td.flag - 1, cur, cnst(1));
      }
      writeVar(td.flag - 1, pre, zero);
    }
  }
  void protectTemps(u32 from) {
    for (u32 k = from; k < tempDtors.n; k++)
      protectTemp(tempDtors[k]);
  }
  // the block's deferred statements at its end; the temporaries of its value
  // above 'from' live on
  RIVR_NOINLINE void leaveBlock(u32 from, u32 mark, u32 ehMark, u32 vmark) {
    bool eh = ehScopes.n > ehMark;
    for (u32 k = tempDtors.n; k-- > from;) {
      tempDtors[k].defers = mark;
      if (eh)
        popTempEhScope(tempDtors[k]);
    }
    runDefers(mark);
    cutDefers(mark);
    endVars(vmark);
    scopedVars.resize(vmark);
    if (!eh)
      return;
    ehScopes.resize(ehMark);
    setEhState(ehMark ? ehScopes.back().padIdx : 0, ehMark ? ehScopes.back().action : 0);
    protectTemps(from);
  }
  // the deferred statements for exceptions from 'first' on are over; what became pending in between stays so
  RIVR_NOINLINE void endThrown(const Stmt* first) {
    u32 e = ehScopes.n, t = tempDtors.n;
    while (e && !(ehScopes[e - 1].deferIdx != ~0u && defers[ehScopes[e - 1].deferIdx] == first))
      e--;
    if (!e)
      return;
    Vec<EhScope> above;
    Vec<u32> temps;
    for (u32 k = e; k < ehScopes.n; k++)
      above.push(ehScopes[k]);
    for (const EhScope& s : above)
      if (s.isTemp) {
        do
          t--;
        while (!tempDtors[t].hasEhScope);
        tempDtors[t].hasEhScope = false;
        temps.push(t);
      }
    ehScopes.resize(e - 1);
    setEhState(e > 1 ? ehScopes.back().padIdx : 0, e > 1 ? ehScopes.back().action : 0);
    for (const EhScope& s : above)
      if (s.isTemp) {
        u32 ti = temps.back();
        temps.pop();
        protectTemp(tempDtors[ti]);
      } else if (s.deferIdx != ~0u && !defers[s.deferIdx]->thrown) {
        cleanupScope(s.deferIdx, false, [&] { stmt(defers[s.deferIdx]); });
      }
  }
  RIVR_NOINLINE void runTempDtors(u32 to) {
    while (tempDtors.n > to) {
      TempDtor td = tempDtors.back();
      tempDtors.pop();
      popTempEhScope(td);
      emitDtor(td);
    }
  }
  // the deferred statements above 'to', the last first (they stay pending
  // for the other ways out). Steps curEhPad/curEhAction past each defer
  // before running it so a throwing destructor never double-destroys itself
  // and still unwinds outer defers/catches.
  // kept: the destructor of the variable that is the result is not; the
  // temporaries above 'temps' are destroyed in turn, the last made first
  RIVR_NOINLINE void runDefers(u32 to, Var* kept = nullptr, u32 temps = UINT32_MAX) {
    u16 savedPad = curEhPad, savedAct = curEhAction;
    TempEnd savedEnd = tempEnd;
    tempEnd = OWN;
    u32 ehIdx = ehScopes.n, t = tempDtors.n;
    for (u32 k = defers.n;;) {
      while (t > temps && tempDtors[t - 1].defers >= k)
        emitDtor(tempDtors[--t]);
      if (k-- <= to)
        break;
      if (f->hasEh && !inEhCleanup) {
        while (ehIdx > 0 && ehScopes[ehIdx - 1].deferIdx != ~0u && ehScopes[ehIdx - 1].deferIdx >= k)
          ehIdx--;
        u16 op = ehIdx ? ehScopes[ehIdx - 1].padIdx : 0;
        u16 oa = ehIdx ? ehScopes[ehIdx - 1].action : 0;
        setEhState(op, oa);
      }
      if (defers[k]->thrown || (kept && defers[k]->var == kept))
        continue;
      u32 dmark = defers.n;
      stmt(defers[k]);
      if (defers.n > dmark) {
        runDefers(dmark);
        defers.resize(dmark);
      }
    }
    tempEnd = savedEnd;
    if (f->hasEh && !inEhCleanup && !cur->term())
      setEhState(savedPad, savedAct);
  }
  // The returns' way out: a return copies the deferred statements until
  // COPIED_DEFERS are, the others share a chain, whose block k runs the last
  // of k statements and goes on to block k - 1. It is lowered as the
  // statements leave scope (cutDefers).
  enum : u32 { COPIED_DEFERS = 16 };
  struct WayOut {
    u32 copied = 0;
    bool used = false;
    Var* kept = nullptr;
    Vec<u32> vals;   // the results' variables
    Vec<Block*> at;  // by k
  } out;
  void goOut(u32 k) {
    if (out.at.n <= k)
      out.at.resize(k + 1);
    if (!out.at[k])
      out.at[k] = newBlock(false);
    br(out.at[k]);
  }
  void emitRet(const Vec<Inst*>& vs) {
    const Vec<AbiPiece>& ps = sigOf(fn).ret.pieces;
    Inst* one = vs.n == 1 && ps.n && isFloatTy(vs[0]->ty) && !isFloatTy(ps[0].ty) ? bits(vs[0], ps[0].ty, ps[0].size) : nullptr;
    Inst* r = emit(Op::Ret);
    r->ty = IT_VOID;
    for (Inst* v : vs)
      addArg(r, one ? one : v);
  }
  RIVR_NOINLINE bool sharesOut(const Vec<Inst*>& vs, Var* kept) {
    if (tempDtors.n || !defers.n || inEhCleanup || (out.copied += defers.n) <= COPIED_DEFERS)
      return false;
    if (!out.used) {
      out.used = true;
      out.kept = kept;
      for (Inst* v : vs)
        out.vals.push(newTemp(v->ty));
    }
    bool same = out.kept == kept && out.vals.n == vs.n;
    for (u32 k = 0; k < vs.n && same; k++)
      same = varTy[out.vals[k]] == vs[k]->ty;
    return same;
  }
  // a return of vs: its own temporaries above tm, then all others go first
  RIVR_NOINLINE void leaveFn(u32 tm, const Vec<Inst*>& vs, Var* kept = nullptr) {
    runTempDtors(tm);
    if (sharesOut(vs, kept)) {
      for (u32 k = 0; k < vs.n; k++)
        writeVar(out.vals[k], cur, vs[k]);
      goOut(defers.n);
      return;
    }
    runDefers(0, kept, 0);
    emitRet(vs);
  }
  // the statements above 'to' leave scope: their part of the shared way out
  RIVR_NOINLINE void cutDefers(u32 to) {
    for (; defers.n > to; defers.pop()) {
      u32 k = defers.n;
      if (k >= out.at.n || !out.at[k])
        continue;
      Block* after = cur;
      u16 pad = curEhPad, act = curEhAction;
      cur = out.at[k];
      out.at[k] = nullptr;
      seal(cur);
      toEnd(cur);
      curEhPad = cur->ehPadIdx;
      curEhAction = cur->ehAction;
      runDefers(k - 1, out.kept);
      if (k > 1) {
        goOut(k - 1);
      } else {
        Vec<Inst*> vs;
        for (u32 v : out.vals)
          vs.push(readVar(v, cur));
        emitRet(vs);
      }
      cur = after;
      curEhPad = pad;
      curEhAction = act;
    }
  }
  Vec<Inst*> sretValue() {
    Vec<Inst*> vs;
    if (sigOf(fn).retPtr)
      vs.push(sretPtr);
    return vs;
  }
  Vec<u32> strGlobal;  // Sym -> global index + 1
  struct EhScope {
    Block* dispatch = nullptr;
    u16 action = 0;
    u16 padIdx = 0;
    u32 deferIdx = ~0u;
    bool isTemp = false;
  };
  Vec<EhScope> ehScopes;
  u16 curEhPad = 0, curEhAction = 0;
  u32 ehPtrSlot = ~0u, ehSelSlot = ~0u;
  bool inEhCleanup = false;

  Lower(IRModule& m, Module& a) : M(m), mod(a) {}

  // the layout while blocks move in it, a ring by id + 1 through 0, its start:
  // f->blocks is in the order of their making until layBlocks
  struct Link {
    u32 prev, next;
  };
  Vec<Link> layout;
  void link(Block* b, u32 after) {
    u32 x = b->id + 1, next = layout[after].next;
    layout[x] = Link{after, next};
    layout[after].next = layout[next].prev = x;
  }
  void unlink(Block* b) {
    Link l = layout[b->id + 1];
    layout[l.prev].next = l.next;
    layout[l.next].prev = l.prev;
  }
  void layBlocks() {
    Vec<Block*> blocks;
    blocks.reserve(f->blocks.n);
    for (u32 x = layout[0].next; x; x = layout[x].next)
      blocks.push(f->blocks[x - 1]);
    f->blocks = std::move(blocks);
  }
  // for constant expressions: what M's globals are, numbered as they are used
  struct Owner {
    Var* var = nullptr;
    Sym str = 0;
    bool any = false;  // the symbol of "" is 0
  };
  Vec<Owner>* owners = nullptr;
  u32 constFlag = 0;  // the global that says whether a value has to be constant
  AbiSig noSig;       // of a function that is not in the module
  u32 own(Var* v, Sym s) {
    owners->resize(M.globals.n);
    (*owners)[M.globals.n - 1] = Owner{v, s, true};
    return M.globals.n - 1;
  }
  ConstHooks* hooks = nullptr;
  u32 idOf(Func* g) {
    if (owners && (g->index >= mod.funcs.n || mod.funcs[g->index] != g))
      hooks->use(g);
    return g->index;
  }
  u32 idOf(Var* v) {
    if (owners && !(v->id < owners->n && (*owners)[v->id].var == v)) {
      Global& g = M.globals.add();
      g.undef = true;
      g.weak = v->weak && v->undef;
      g.size = v->ty->size();
      v->id = own(v, 0);
    }
    return v->id;
  }

  RIVR_NOINLINE Block* newBlock(bool sealed) {
    Block* b = f->newBlock(nullptr, sealed);
    layout.push(Link{0, 0});
    link(b, layout[0].prev);
    b->reachable = false;
    b->ehPadIdx = curEhPad;
    b->ehAction = curEhAction;
    return b;
  }
  // Block::ehPadIdx and ehAction are 16 bits wide
  u16 ehIndex(u32 n) {
    if (n == UINT16_MAX + 1u)
      errorAt(fn->loc, "more than %u exception scopes in '%s'", UINT16_MAX, S(fn->name));
    return (u16)n;
  }
  i32 addEhType(Var* ti) {
    i32 gi = ti ? (i32)ti->id : -1;
    for (u32 i = 0; i < f->ehTypes.n; i++)
      if (f->ehTypes[i] == gi)
        return (i32)i + 1;
    f->ehTypes.push(gi);
    return (i32)f->ehTypes.n;
  }
  u16 addEhAction(i32 filter, u16 next) {
    f->ehActions.push(makePair(filter, (i32)next));
    return ehIndex(f->ehActions.n);
  }
  u16 regEhPad(Block* lp) {
    lp->isEhPad = true;
    lp->ehPadIdx = 0;
    lp->ehAction = 0;
    f->ehPads.push(lp);
    return ehIndex(f->ehPads.n);
  }
  void setEhState(u16 pad, u16 act) {
    if (curEhPad == pad && curEhAction == act)
      return;
    curEhPad = pad;
    curEhAction = act;
    if (!cur->term()) {
      Block* nb = newBlock(true);
      br(nb);
      cur = nb;
    }
  }
  void emitEhResume(Block* outerDisp) {
    if (outerDisp) {
      br(outerDisp);
    } else {
      Inst* exPtr = emit(Op::Load, slotAt(ehPtrSlot));
      exPtr->size = M.wordBits / 8;
      Inst* c = emit(Op::Call, exPtr);
      c->imm = mod.fnUnwindResume->index;
      c->ty = IT_VOID;
      memSync();
      mem.clear();
      Inst* r = emit(Op::Ret);
      r->ty = IT_VOID;
      r->imm = RET_NEVER;
    }
    deadBlock();
  }
  // temporaries with destructors, or blocks with deferred statements
  bool hasEhExpr(Expr* e) const {
    if (!e)
      return false;
    if (e->ty && e->ty->plain()->kind == Type::Struct && e->ty->plain()->sd->dtor)
      return true;
    if (hasEhExpr(e->a) || ((e->k == EK::Binary || e->k == EK::Index) && hasEhExpr(e->b)) ||
        ((e->k == EK::If || e->k == EK::Block || e->k == EK::Switch) && hasEhStmt(e->st)))
      return true;
    for (Expr* a : e->args)
      if (hasEhExpr(a))
        return true;
    return false;
  }
  bool hasEhStmt(Stmt* s) const {
    if (!s)
      return false;
    if (mod.emitEhFrame && (hasEhExpr(s->e) || hasEhExpr(s->lhs)))
      return true;
    switch (s->k) {
    case SK::Try: return true;
    case SK::Defer: return mod.emitEhFrame;
    case SK::Block:
    case SK::Inline:
      for (Stmt* b : s->body)
        if (hasEhStmt(b))
          return true;
      return false;
    case SK::If:
    case SK::While: return hasEhStmt(s->then_) || hasEhStmt(s->else_);
    case SK::Switch:
      for (const Case& c : s->cases)
        if (hasEhStmt(c.body))
          return true;
      return false;
    default: return false;
    }
  }
  void toEnd(Block* b) {
    unlink(b);
    link(b, layout[0].prev);
  }
  // a new block placed right after block 'after', for a fall-through layout
  RIVR_NOINLINE Block* newBlockAfter(Block* after) {
    Block* b = newBlock(false);
    unlink(b);
    link(b, after->id + 1);
    return b;
  }
  Inst* mk(Op op, Block* b) { return f->newInst(op, IT_W, b, curLoc); }
  RIVR_NOINLINE Inst* emit(Op op, Inst* a = nullptr, Inst* b = nullptr) {
    Inst* i = mk(op, cur);
    if (a)
      addArg(i, a);
    if (b)
      addArg(i, b);
    cur->insts.push(i);
    return i;
  }

  // --- value numbering while building: a pure instruction just emitted
  // is dropped again when the block already computes the same value ---
  struct VnEnt {
    u64 h;
    Inst* i;
    i32 next;
  };
  Vec<VnEnt> vnEnts;
  Vec<i32> vnHeads;
  Vec<u32> vnGen;
  u32 vnEpoch = 0;
  Block* vnBlock = nullptr;
  void vnReset() {
    vnEnts.clear();
    vnBlock = nullptr;
    if (!vnHeads.n) {
      vnHeads.assign(1024, -1);
      vnGen.assign(1024, 0);
      vnEpoch = 1;
    } else if (++vnEpoch == 0) {
      vnGen.fill(0);
      vnEpoch = 1;
    }
  }
  void vnSync() {
    if (vnBlock != cur) {
      vnEnts.clear();
      vnBlock = cur;
      if (++vnEpoch == 0) {
        vnGen.fill(0);
        vnEpoch = 1;
      }
    }
  }
  RIVR_NOINLINE void vnGrow() {
    u32 n = vnHeads.n * 2;
    vnHeads.assign(n, -1);
    vnGen.assign(n, vnEpoch);
    for (u32 k = 0; k < vnEnts.n; k++) {
      u32 b = defHash(vnEnts[k].h) & (n - 1);
      vnEnts[k].next = vnHeads[b];
      vnHeads[b] = (i32)k;
    }
  }
  static bool vnSameArg(Inst* a, Inst* b) {
    return a == b || (isC(a) && isC(b) && a->ty == b->ty && a->imm == b->imm);
  }
  static u64 vnArgKey(Inst* a) {
    return isC(a) ? ((u64)a->imm * 0x9E3779B97F4A7C15ull) ^ a->ty : (u64)(uintptr_t)a * 0xC2B2AE3D27D4EB4Full;
  }
  RIVR_NOINLINE Inst* vnEmit(Op op, Inst* a = nullptr, Inst* b = nullptr, u8 ty = IT_W, i64 imm = 0, u8 size = 0, bool sign = false, u32 aux = 0) {
    vnSync();
    u32 nargs = (a ? 1u : 0u) + (b ? 1u : 0u);
    bool useAux = op == Op::Crc32 || op == Op::FMA || op == Op::Add;
    u64 h = (u64)op * 1000003u ^ (u64)ty * 7919u ^ (u64)imm * 31u ^ (u64)size << 8 ^ (u64)sign ^
            (useAux ? (u64)aux * 131u : 0);
    if (nargs) {
      u64 a0 = vnArgKey(a), a1 = b ? vnArgKey(b) : 0;
      if (commutative(op) && a1 < a0)
        std::swap(a0, a1);
      h = h ^ a0 ^ (a1 * 31);
    }
    u32 mask = vnHeads.n - 1, bkt = defHash(h) & mask;
    i32 head = vnGen[bkt] == vnEpoch ? vnHeads[bkt] : -1;
    for (i32 e = head; e >= 0; e = vnEnts[e].next) {
      Inst* x = vnEnts[e].i;
      if (vnEnts[e].h != h || x->op != op || x->ty != ty || x->imm != imm || x->size != size ||
          x->sign != sign || (useAux && x->aux != aux) || x->args.n != nargs)
        continue;
      bool eq = !nargs || (nargs == 1 ? vnSameArg(x->args[0], a)
                                      : ((vnSameArg(x->args[0], a) && vnSameArg(x->args[1], b)) ||
                                         (commutative(op) && vnSameArg(x->args[0], b) && vnSameArg(x->args[1], a))));
      if (eq)
        return x;
    }
    Inst* i = emit(op, a, b);
    i->ty = ty;
    i->imm = imm;
    i->size = size;
    i->sign = sign;
    i->aux = aux;
    vnEnts.pushFast(VnEnt{h, i, head});
    vnHeads[bkt] = (i32)vnEnts.n - 1;
    vnGen[bkt] = vnEpoch;
    if (vnEnts.n > 2 * vnHeads.n)
      vnGrow();
    return i;
  }

  // --- stack slot memory within a block: store to load forwarding, loads
  // reused, stores overwritten before any read dropped. Calls and accesses
  // through other pointers forget or read everything. ---
  struct MemEnt {
    u32 slot;
    i64 off;
    u32 size;
    Inst* val;
    Inst* store;
  };
  Vec<MemEnt> mem;
  Block* memBlock = nullptr;
  RIVR_NOINLINE void memSync() {
    if (memBlock != cur) {
      mem.clear();
      memBlock = cur;
    }
  }
  RIVR_NOINLINE static bool slotLoc(Inst* a, u32& slot, i64& off) {
    off = 0;
    if (a->op == Op::Add && a->args[1]->op == Op::Const && a->args[0]->op == Op::Slot) {
      off = a->args[1]->imm;
      a = a->args[0];
    }
    if (a->op != Op::Slot)
      return false;
    slot = (u32)a->imm;
    return true;
  }
  void memReadAll() {
    for (MemEnt& e : mem)
      e.store = nullptr;
  }
  static bool overlap(const MemEnt& e, u32 slot, i64 off, u32 size) {
    return e.slot == slot && e.off < off + (i64)size && off < e.off + (i64)e.size;
  }
  // word constants are kept sign extended from the word size
  i64 canon(i64 v) { return canonW(v, M.wordBits); }
  RIVR_NOINLINE Inst* cnst(i64 v) { return vnEmit(Op::Const, nullptr, nullptr, IT_W, canon(v)); }
  RIVR_NOINLINE Inst* icnst(i64 v, u8 ty) {
    if (!isWideTy(ty))
      return cnst(v);
    return vnEmit(Op::Const, nullptr, nullptr, ty, canonTy(v, ty, M.wordBits));
  }
  static bool isC(Inst* i) { return i->op == Op::Const; }

  RIVR_NOINLINE Inst* bin(Op op, Inst* a, Inst* b, u32 aux = 0) {
    Simplified s;
    if (simplifyBinary(op, a, b, M.wordBits, s))
      return s.value ? s.value : isCmp(op) ? cnst(s.k)
                                           : icnst(s.k, a->ty);
    Inst* x;
    i64 k;
    if (reassociate(op, a, b, M.wordBits, x, k))
      return bin(op, x, cnst(k));
    if (isC(b)) {
      u32 w = a->ty == IT_I64 ? 64 : a->ty == IT_I32 ? 32
                                                     : M.wordBits;
      u64 uv = (u64)b->imm & lowMask(w);
      if (uv > 1 && isPow2(uv)) {
        if (op == Op::Mul)
          return bin(Op::Shl, a, icnst(log2u(uv), a->ty));
        if (op == Op::DivU)
          return bin(Op::ShrL, a, icnst(log2u(uv), a->ty));
        if (op == Op::RemU)
          return bin(Op::And, a, icnst((i64)(uv - 1), a->ty));
      }
    }
    // x - c is x + -c, so equal sums are numbered alike
    if (op == Op::Sub && isC(b))
      return bin(Op::Add, a, icnst((i64)(0 - (u64)b->imm), a->ty));
    return vnEmit(op, a, b, isCmp(op) ? (u8)IT_W : a->ty, 0, 0, false, aux);
  }
  RIVR_NOINLINE Inst* un(Op op, Inst* a) {
    i64 r;
    if (isC(a) && foldUnary(op, a->ty, a->ty, a->imm, 0, false, M.wordBits, r))
      return icnst(r, a->ty);
    if (a->op == op)
      return op == Op::Abs ? a : a->args[0];  // abs(abs(x)), -(-x), ~~x
    return vnEmit(op, a, nullptr, a->ty);
  }

  // --- floating point ---
  RIVR_NOINLINE u8 ity(Type* t) {
    if (t->isFloat())
      return floatTy(t->bits);
    if (t->isInt() && t->bits > M.wordBits)
      return t->bits > 32 ? IT_I64 : IT_I32;
    return t->kind == Type::Void ? IT_VOID : IT_W;
  }
  RIVR_NOINLINE u32 newTemp(u8 ty) {
    varTy.push(ty);
    return nvars++;
  }
  Inst* fcnst(u64 bits, u8 ty) { return vnEmit(Op::Const, nullptr, nullptr, ty, (i64)bits); }
  // constants are folded at their own precision
  static double fval(Inst* c) { return decodeFloat(c->ty, c->imm); }
  bool mainVoid = false;
  Inst* fconst(double v, u8 ty) { return fcnst((u64)encodeFloat(ty, v), ty); }
  static bool foldable(Inst* c) { return isC(c) && (c->ty == IT_F16 || c->ty == IT_F32 || c->ty == IT_F64); }
  RIVR_NOINLINE Inst* fbin(Op op, Inst* a, Inst* b) {
    u8 ty = a->ty;
    i64 r;
    if (foldable(a) && foldable(b) && foldBinary(op, ty, a->imm, b->imm, M.wordBits, r))
      return isFCmp(op) ? cnst(r) : fcnst((u64)r, ty);
    return vnEmit(op, a, b, isFCmp(op) ? (u8)IT_W : ty);
  }
  RIVR_NOINLINE Inst* fneg(Inst* a) {
    if (foldable(a))
      return fcnst((u64)a->imm ^ 1ull << (floatBits(a->ty) - 1), a->ty);
    if (a->op == Op::FNeg)
      return a->args[0];
    return vnEmit(Op::FNeg, a, nullptr, a->ty);
  }
  RIVR_NOINLINE Inst* farith(Tok op, Inst* a, Inst* b) {
    switch (op) {
    case T_PLUS: return fbin(Op::FAdd, a, b);
    case T_MINUS: return fbin(Op::FSub, a, b);
    case T_STAR: return fbin(Op::FMul, a, b);
    case T_SLASH: return fbin(Op::FDiv, a, b);
    default: fatal("internal: bad float operator");
    }
  }
  // x where c holds, else y, by a branch and a temporary
  RIVR_NOINLINE Inst* branchSelect(Inst* c, Inst* x, Inst* y, u8 ty) {
    u32 tv = newTemp(ty);
    Block* e0 = cur;
    u32 d0 = defs;
    Block *th = newBlock(false), *el = newBlock(false), *join = newBlock(false);
    condbr(c, th, el);
    seal(th);
    seal(el);
    cur = th;
    writeVar(tv, cur, x);
    br(join);
    cur = el;
    writeVar(tv, cur, y);
    br(join);
    region(e0, d0, join);
    seal(join);
    cur = join;
    return readVar(tv, join);
  }
  RIVR_NOINLINE Inst* select(Inst* c, Inst* x, Inst* y, u8 ty) {
    if (isC(c))
      return c->imm ? x : y;
    if (vnSameArg(x, y))
      return x;
    Inst* i = emit(Op::Select, c, x);
    addArg(i, y);
    i->ty = ty;
    return i;
  }
  // integer and float of one size: the Bitcast op, folded for constants
  RIVR_NOINLINE Inst* bitcast(Expr* e) {
    Type *from = e->args[0]->ty->plain(), *to = e->ty->plain();
    Inst* a = rval(e->args[0]);
    if (from->isFloat() == to->isFloat())
      return to->isInt() && to->sign != from->sign ? norm(a, to) : a;
    u8 ty = ity(to);
    i64 r;
    Inst* v;
    if (isC(a) && foldUnary(Op::Bitcast, ty, a->ty, a->imm, 0, false, M.wordBits, r))
      v = to->isFloat() ? fcnst((u64)r, ty) : icnst(r, ty);
    else
      v = conv(Op::Bitcast, a, ty, false);
    return to->isInt() && to->sign ? norm(v, to) : v;
  }

  u8 vecTy(Type* t) const {
    Type* e = t->sd->fields[0].ty->elem->plain();
    const u8 ty = (u8)(e == types.tf32 ? (u32)IT_VF32 : e == types.tf64 ? (u32)IT_VF64
                                                                        : IT_V8 + __builtin_ctz((u32)e->size()));
    // a unit of wide floats and narrower integers holds the bytes as floats
    return !isVecFloat(ty) && t->size() > M.vec.bytes ? (u8)IT_VF64 : ty;
  }
  // the vector of type t at a, or the store of v there
  RIVR_NOINLINE Inst* vecAccess(Inst* a, Type* t, Inst* v = nullptr) { return vecAccess(a, vecTy(t), (u32)t->size(), v); }
  RIVR_NOINLINE Inst* vecAccess(Inst* a, u8 ty, u32 bytes, Inst* v = nullptr) {
    Inst* n = cnst(bytes / laneBytes(ty));
    if (!M.vec.bytes) {
      n = emit(Op::VLen, n);
      n->ty = IT_W;
      n->imm = laneBytes(ty);
    }
    Inst* i = v ? emit(Op::VStore, a, v) : emit(Op::VLoad, a);
    if (v)
      v->ty = ty;
    i->ty = v ? (u8)IT_VOID : ty;
    i->size = (u8)laneBytes(ty);
    i->tc = TC_ANY;
    addArg(i, n);
    return i;
  }
  // an instruction of the target on vectors in memory
  RIVR_NOINLINE Inst* vecMachine(Expr* e) {
    auto at = [&](u32 k) { return e->args[k]->ty->plain()->elem->plain(); };
    auto arg = [&](u32 k) {
      Inst* v = rval(e->args[k]);
      return e->args[k]->ty->plain()->kind == Type::Ptr ? vecAccess(v, at(k)) : v;
    };
    Vec<Inst*> as;
    for (u32 k = 2; k < e->args.n; k++)
      as.push(arg(k));
    Inst* r = emit(e->args[0]->ival ? Op::VMach : Op::VSplat, as[0]);
    for (u32 k = 1; k < as.n; k++)
      addArg(r, as[k]);
    if (e->args[0]->ival || isVecTy(r->args[0]->ty)) {
      r->op = e->builtin == BI_VEC_MACHINE_MEM ? Op::VMachMem : Op::VMach;
      r->imm = (i64)e->args[0]->ival;
    }
    if (r->op == Op::VMachMem)
      mem.clear();
    if (e->ty->kind == Type::Void && e->args[1]->k == EK::Int) {
      r->ty = IT_VOID;
      return nullptr;
    }
    if (e->args[1]->k == EK::Int)
      return norm(r, e->ty->plain());
    vecAccess(rval(e->args[1]), at(1), r);
    mem.clear();
    return nullptr;
  }

  // sqrt, abs, min, max and fma: float operations, integers by selects
  RIVR_NOINLINE Inst* builtin(Expr* e) {
    if (e->builtin == BI_BITCAST)
      return bitcast(e);
    if (e->builtin == BI_BUILD_ERROR) {
      Inst* x = emit(Op::BuildError, toWord(rval(e->args[0])));
      x->ty = IT_VOID;
      x->imm = e->args[1]->sym;
      return nullptr;
    }
    // the frame table: a global the compiler fills once the code is placed
    if (e->builtin == BI_EH_FRAME) {
      if (M.ehFrame < 0) {
        Global& g = M.globals.add();
        g.name = strtab.intern("__rv_eh_frame");
        g.sect = Global::RELRO;
        g.align = M.ptrBits / 8;
        M.ehFrame = (i32)M.globals.n - 1;
      }
      return vnEmit(Op::Global, nullptr, nullptr, IT_W, M.ehFrame);
    }
    if (e->builtin == BI_VASTART) {
      vaStart(rval(e->args[0]));
      return nullptr;
    }
    if (e->builtin == BI_STACK_POINTER || e->builtin == BI_PROGRAM_COUNTER)
      return emit(e->builtin == BI_STACK_POINTER ? Op::Sp : Op::Pc);
    if (e->builtin == BI_RETURN_ADDRESS) {
      // three bytes on the stack, the word address in the last two, the high byte first
      if (M.cc == CC_AVR) {
        Inst* v = loadPiece(vnEmit(Op::VaStack, nullptr, nullptr, IT_W, -2), AbiPiece{IT_W, 2, false, 0, 0});
        return vnEmit(Op::Bswap, v, nullptr, IT_W, 16);
      }
      if (!M.raOnStack)
        return emit(Op::RetAddr);
      return loadPiece(vnEmit(Op::VaStack, nullptr, nullptr, IT_W, -(i64)M.raOnStack), AbiPiece{IT_W, (u8)(M.ptrBits / 8), false, 0, 0});
    }
    if (e->builtin == BI_ALLOCA) {
      Inst* n = rval(e->args[0]);
      if (n->ty == IT_I64)
        n = emit(Op::Trunc64, n);
      f->hasAlloca = true;
      memSync();
      return emit(Op::Alloca, n);
    }
    if (e->builtin == BI_STACK_SAVE) {
      f->hasAlloca = true;
      return emit(Op::StackSave);
    }
    if (e->builtin == BI_STACK_RESTORE) {
      Inst* sp = rval(e->args[0]);
      f->hasAlloca = true;
      memSync();
      mem.clear();
      Inst* s = emit(Op::StackRestore, sp);
      s->ty = IT_VOID;
      return nullptr;
    }
    // flushes the register stack or windows; the backing store (IA-64) or 0
    if (e->builtin == BI_REGISTER_STACK)
      return M.regStack ? emit(Op::Bsp) : cnst(0);
    // the frame pointer where CFAs may be based on it, else 0
    if (e->builtin == BI_FRAME_POINTER)
      return M.framePtr ? emit(Op::Fp) : cnst(0);
    auto fence = [&](Fence k) {
      memSync();
      mem.clear();
      Inst* r = emit(Op::AtomicRmw);
      r->ty = IT_VOID;
      r->imm = fenceImm(k);
    };
    // C passes the memory order as a last constant argument, else the
    // operations are sequentially consistent
    auto order = [&](u32 k) { return e->args.n > k ? (MemOrder)e->args[k]->ival : MO_SEQ_CST; };
    if (e->builtin == BI_ATOMIC_FENCE) {
      static const Fence kinds[MO_COUNT] = {FENCE_ACQUIRE, FENCE_ACQUIRE, FENCE_ACQUIRE, FENCE_RELEASE, FENCE_ACQ_REL, FENCE_SEQ_CST};
      fence(kinds[order(0)]);
      return nullptr;
    }
    if ((e->builtin >= BI_ATOMIC_ADD && e->builtin <= BI_ATOMIC_CMPXCHG) || e->builtin == BI_ATOMIC_LOAD ||
        e->builtin == BI_ATOMIC_STORE) {
      Type* t = e->args[0]->ty->plain()->elem->plain();
      Inst* ptr = rval(e->args[0]);
      u8 sz = (u8)t->size();
      u8 rty = ity(t);
      auto res = [&](Inst* r) { return t->kind == Type::Bool ? normBits(r, 8, false) : norm(r, t); };
      bool ld = e->builtin == BI_ATOMIC_LOAD, st = e->builtin == BI_ATOMIC_STORE;
      // loads and stores of words between fences, wider ones through the
      // operations (the lock of 32-bit targets' 64-bit atomics), stores too
      // where the operations take a lock (SPARC V7/V8)
      if ((ld || st) && sz * 8u <= M.wordBits && !(st && (M.features & FT_ATOMIC_CALLS))) {
        if (st) {
          Inst* v = rval(e->args[1]);
          MemOrder mo = order(2);
          if (mo != MO_RELAXED)
            fence(mo == MO_SEQ_CST ? FENCE_PRE_STORE_SC : FENCE_PRE_STORE);
          store(ptr, v, sz, true);
          if (mo == MO_SEQ_CST)
            fence(FENCE_POST_STORE);
          return nullptr;
        }
        MemOrder mo = order(1);
        if (mo == MO_SEQ_CST)
          fence(FENCE_PRE_LOAD);
        Inst* r = load(ptr, types.volat(t), TC_ANY);
        if (mo != MO_RELAXED)
          fence(FENCE_POST_LOAD);
        return r;
      }
      if (e->builtin == BI_ATOMIC_CMPXCHG) {
        Inst* exp = rval(e->args[1]);
        Inst* des = rval(e->args[2]);
        memSync();
        mem.clear();
        Inst* r = emit(Op::AtomicCmpXchg, ptr, exp);
        addArg(r, des);
        r->ty = rty;
        r->size = sz;
        return res(r);
      }
      Inst* val = ld ? cnst(0) : rval(e->args[1]);
      memSync();
      mem.clear();
      Inst* r = emit(Op::AtomicRmw, ptr, val);
      r->ty = rty;
      r->size = sz;
      r->imm = e->builtin == BI_ATOMIC_ADD   ? AO_ADD
               : e->builtin == BI_ATOMIC_OR  ? AO_OR
               : e->builtin == BI_ATOMIC_AND ? AO_AND
               : e->builtin == BI_ATOMIC_XOR ? AO_XOR
               : ld                          ? AO_LOAD
                                             : AO_XCHG;  // stores too
      return st ? nullptr : res(r);
    }
    if (e->builtin == BI_PREFETCH) {
      Inst* addr = rval(e->args[0]);
      Inst* rw = e->args.n > 1 ? rval(e->args[1]) : nullptr;
      Inst* p = emit(Op::Prefetch, addr);
      p->ty = IT_VOID;
      p->imm = rw && isC(rw) ? rw->imm : 0;
      return nullptr;
    }
    if (e->builtin == BI_CONST_EVAL)
      return owners ? load(vnEmit(Op::Global, nullptr, nullptr, IT_W, constFlag), e->ty, TC_ANY) : cnst(0);
    if (e->builtin == BI_VEC_MACHINE || e->builtin == BI_VEC_MACHINE_MEM)
      return vecMachine(e);
    if (e->builtin == BI_SRET_ADDR)
      return sretPtr;
    if (e->builtin == BI_TRAP) {
      if (!M.trapBytes) {
        Block* b = newBlock(false);
        br(b);
        cur = b;
        br(b);
        seal(b);
        deadBlock();
        return nullptr;
      }
      Inst* t = emit(Op::Asm);
      t->ty = IT_VOID;
      t->imm = M.asms.n;
      t->vol = true;
      AsmBlob& blob = M.asms.add();
      blob.vol = blob.clobMem = true;
      while (blob.bytes.n < M.trapBytes) {
        u8 word[sizeof(M.trap)];
        u32 n = M.trapBytes < sizeof(word) ? M.trapBytes : (u32)sizeof(word);
        setN(word, M.trap, n, M.bigEndian);
        for (u32 j = 0; j < n; j++)
          blob.bytes.push(word[j]);
      }
    }
    if (e->builtin == BI_UNREACHABLE || e->builtin == BI_TRAP) {
      Inst* r = emit(Op::Ret);
      r->ty = IT_VOID;
      r->imm = RET_NEVER;
      deadBlock();
      return nullptr;
    }
    if (e->builtin == BI_CRC32 || e->builtin == BI_CRC32C) {
      Inst* crc = rval(e->args[0]);
      Inst* val = rval(e->args[1]);
      u32 bytes = (u32)e->args[1]->ty->plain()->size();
      bool castagnoli = e->builtin == BI_CRC32C;
      u8 rty = ity(e->ty->plain());
      if (isC(crc) && isC(val))
        return icnst((i64)foldCrc32((u32)crc->imm, (u64)val->imm, bytes, castagnoli), rty);
      return vnEmit(Op::Crc32, crc, val, rty, 0, (u8)bytes, false, castagnoli ? 1 : 0);
    }
    Type* t = e->ty->plain();
    u8 ty = ity(t);
    Inst* a = rval(e->args[0]);
    if (e->builtin == BI_FROUND)
      return vnEmit(Op::FRound, a, nullptr, ty, (i64)e->args[1]->ival);
    Inst* b = e->args.n > 1 ? rval(e->args[1]) : nullptr;
    if (t->isFloat() && (e->builtin == BI_MIN || e->builtin == BI_MAX)) {
      u8 mode = e->args.n > 2 ? (u8)e->args[2]->ival : (u8)FMM_ORD;
      if (mode == FMM_ORD && !hasFMinMax(M, FMM_ORD))
        return branchSelect(e->builtin == BI_MIN ? fbin(Op::FLt, a, b) : fbin(Op::FLt, b, a), a, b, ty);
      return vnEmit(e->builtin == BI_MIN ? Op::FMin : Op::FMax, a, b, ty, mode);
    }
    Inst* c = e->args.n > 2 ? rval(e->args[2]) : nullptr;
    if (t->isFloat()) {
      Op op = Op::FSqrt;
      switch ((Builtin)e->builtin) {
      case BI_ABS: op = Op::FAbs; break;
      case BI_FMA: op = Op::FMA; break;
      default: break;
      }
      if (!c)
        return vnEmit(op, a, b, ty);
      Inst* i = emit(op, a, b);
      addArg(i, c);
      i->ty = ty;
      return i;
    }
    bool s = t->sign;
    switch ((Builtin)e->builtin) {
    case BI_CLZ:
    case BI_CTZ:
    case BI_POPCOUNT: {
      Op op = e->builtin == BI_CLZ ? Op::Clz : e->builtin == BI_CTZ ? Op::Ctz
                                                                    : Op::Popcnt;
      i64 r;
      if (isC(a) && foldUnary(op, ty, ty, a->imm, t->bits, false, M.wordBits, r))
        return icnst(r, ty);
      return vnEmit(op, a, nullptr, ty, t->bits, 0, e->noOvf);
    }
    case BI_BSWAP:
    case BI_BITREV: {
      Op op = e->builtin == BI_BSWAP ? Op::Bswap : Op::BitRev;
      i64 r;
      if (isC(a) && foldUnary(op, ty, ty, a->imm, t->bits, false, M.wordBits, r))
        return norm(icnst(r, ty), t);
      return norm(vnEmit(op, a, nullptr, ty, t->bits), t);
    }
    case BI_UMULH:
    case BI_SMULH: {
      if (t->bits < M.wordBits) {
        Inst* p = bin(Op::Mul, a, b);
        return norm(bin(s ? Op::ShrA : Op::ShrL, p, icnst(t->bits, ty)), t);
      }
      if (s && ty == IT_W && M.features & FT_MULHS)
        return bin(Op::MulHS, a, b);
      Inst* hi = bin(Op::MulHU, a, b);
      if (s) {
        Inst* sh = icnst(t->bits - 1, ty);
        Inst* am = bin(Op::And, bin(Op::ShrA, a, sh), b);
        Inst* bm = bin(Op::And, bin(Op::ShrA, b, sh), a);
        hi = bin(Op::Sub, bin(Op::Sub, hi, am), bm);
      }
      return hi;
    }
    case BI_CLMUL:
    case BI_CLMULH: {
      Op op = e->builtin == BI_CLMUL ? Op::Clmul : Op::ClmulH;
      i64 r;
      if (isC(a) && isC(b) && foldBinary(op, ty, a->imm, b->imm, M.wordBits, r, t->bits))
        return icnst(r, ty);
      return vnEmit(op, a, b, ty, t->bits);
    }
    case BI_ABS:
      if (!s)
        return a;
      return intAbs(a, t);
    case BI_MIN:
      return ty == IT_W ? bin(s ? Op::SMin : Op::UMin, a, b)
                        : select(bin(s ? Op::LtS : Op::LtU, a, b), a, b, ty);
    default:
      return ty == IT_W ? bin(s ? Op::SMax : Op::UMax, a, b)
                        : select(bin(s ? Op::LtS : Op::LtU, b, a), a, b, ty);
    }
  }

  Inst* intAbs(Inst* a, Type* t) {
    u8 ty = ity(t);
    if (ty == IT_W)
      return norm(un(Op::Abs, a), t);
    Inst* neg = un(Op::Neg, a);
    return norm(select(bin(Op::LtS, a, icnst(0, ty)), neg, a, ty), t);
  }

  // C library functions that are an operation of the target, by name and type
  struct LibOp {
    const char* name;
    Op op;
    u8 ty, nargs;
    u8 mode;  // FRoundMode
  };
  static constexpr LibOp libOps[] = {
      {"abs", Op::Abs, IT_W, 1, 0},
      {"labs", Op::Abs, IT_W, 1, 0},
      {"llabs", Op::Abs, IT_W, 1, 0},
      {"fabs", Op::FAbs, IT_F64, 1, 0},
      {"fabsf", Op::FAbs, IT_F32, 1, 0},
      {"sqrt", Op::FSqrt, IT_F64, 1, 0},
      {"sqrtf", Op::FSqrt, IT_F32, 1, 0},
      {"fma", Op::FMA, IT_F64, 3, 0},
      {"fmaf", Op::FMA, IT_F32, 3, 0},
      {"lrint", Op::FRint, IT_F64, 1, 0},
      {"lrintf", Op::FRint, IT_F32, 1, 0},
      {"llrint", Op::FRint, IT_F64, 1, 0},
      {"llrintf", Op::FRint, IT_F32, 1, 0},
      {"trunc", Op::FRound, IT_F64, 1, FR_TRUNC},
      {"truncf", Op::FRound, IT_F32, 1, FR_TRUNC},
      {"floor", Op::FRound, IT_F64, 1, FR_FLOOR},
      {"floorf", Op::FRound, IT_F32, 1, FR_FLOOR},
      {"ceil", Op::FRound, IT_F64, 1, FR_CEIL},
      {"ceilf", Op::FRound, IT_F32, 1, FR_CEIL},
      {"round", Op::FRound, IT_F64, 1, FR_ROUND},
      {"roundf", Op::FRound, IT_F32, 1, FR_ROUND},
      {"fmin", Op::FMin, IT_F64, 2, FMM_NUM},
      {"fminf", Op::FMin, IT_F32, 2, FMM_NUM},
      {"fmax", Op::FMax, IT_F64, 2, FMM_NUM},
      {"fmaxf", Op::FMax, IT_F32, 2, FMM_NUM},
      {"fminimum", Op::FMin, IT_F64, 2, FMM_IEEE},
      {"fminimumf", Op::FMin, IT_F32, 2, FMM_IEEE},
      {"fmaximum", Op::FMax, IT_F64, 2, FMM_IEEE},
      {"fmaximumf", Op::FMax, IT_F32, 2, FMM_IEEE},
  };
  Vec<u8> libOf;  // by name: its index in libOps + 1
  RIVR_NOINLINE const LibOp* libOp(Func* g) {
    if (!libOf.n)
      for (u32 k = 0; k < countof(libOps); k++) {
        ::Sym s = strtab.intern(libOps[k].name);
        if (libOf.n <= s)
          libOf.resize(s + 1);
        libOf[s] = (u8)(k + 1);
      }
    if (g->name >= libOf.n || !libOf[g->name])
      return nullptr;
    const LibOp& o = libOps[libOf[g->name] - 1];
    Type* ft = g->ty;
    if (ft->params.n != o.nargs)
      return nullptr;
    Type *t = ft->params[0], *r = ft->elem;
    if (o.op == Op::FRint ? !r->isInt() || ity(r) != IT_W : r != t)
      return nullptr;
    for (Type* p : ft->params)
      if (p != t)
        return nullptr;
    if (o.op == Op::Abs)
      return t->isInt() && t->sign && t->bits >= 32 ? &o : nullptr;
    if (!t->isFloat() || ity(t) != o.ty)
      return nullptr;
    bool has = o.op == Op::FSqrt    ? (M.features & FT_FSQRT) != 0
               : o.op == Op::FMA    ? hasFMA(M.features, o.ty)
               : o.op == Op::FRound ? (M.features & FT_FROUND) && M.froundModes >> o.mode & 1
               : o.op == Op::FRint  ? (M.features & FT_FRINT) != 0 && !(M.softDouble && o.ty == IT_F64)
               : (o.op == Op::FMin || o.op == Op::FMax)
                   ? !(M.softDouble && o.ty == IT_F64) &&
                         (hasFMinMax(M, o.mode) || (M.fast && (M.features & FT_FMINMAX) && M.fminmaxModes != 0))
                   : true;
    return has ? &o : nullptr;
  }
  // null: the call itself (sqrt sets errno for negative arguments, only they
  // need it then)
  RIVR_NOINLINE Inst* libCall(Expr* e) {
    const LibOp* o = libOp(e->fn);
    if (!o || (o->op == Op::FSqrt && M.mathErrno && M.size))
      return nullptr;
    Inst* a[3] = {};
    for (u32 k = 0; k < o->nargs; k++)
      a[k] = rval(e->args[k]);
    if (o->op == Op::Abs)
      return intAbs(a[0], e->fn->ty->elem);
    if (o->op == Op::FSqrt && M.mathErrno) {
      u32 tv = newTemp(o->ty);
      Block* e0 = cur;
      u32 d0 = defs;
      Block *lib = newBlock(false), *join = newBlock(false);
      Inst* r = vnEmit(Op::FSqrt, a[0], nullptr, o->ty);
      writeVar(tv, cur, r);
      condbr(fbin(Op::FLt, a[0], fconst(0, o->ty)), lib, join);
      seal(lib);
      cur = lib;
      memSync();
      mem.clear();
      Inst* c = emit(Op::Call, a[0]);
      c->imm = idOf(e->fn);
      c->ty = o->ty;
      writeVar(tv, cur, c);
      br(join);
      region(e0, d0, join);
      seal(join);
      cur = join;
      mem.clear();
      return readVar(tv, join);
    }
    if (o->op == Op::FRint)
      return norm(vnEmit(Op::FRint, a[0], nullptr, IT_W), e->fn->ty->elem);
    if (!a[2])
      return vnEmit(o->op, a[0], a[1], o->ty, o->mode);
    Inst* i = emit(o->op, a[0], a[1]);
    addArg(i, a[2]);
    i->ty = o->ty;
    i->imm = o->mode;
    return i;
  }

  // value conversions between integer and float, and between float widths
  Inst* conv(Op op, Inst* a, u8 ty, bool sign) { return vnEmit(op, a, nullptr, ty, 0, 0, sign); }
  // the target's system call function (Target::syscallFn), null for system calls
  RIVR_NOINLINE Func* sysFn(const Loc& l) {
    if (!M.syscallFn)
      return nullptr;
    for (Func* g : mod.funcs) {
      if (S(g->name) != std::string_view(M.syscallFn))
        continue;
      bool ok = ity(g->ret) == IT_W;
      for (Param& p : g->params)
        ok &= ity(p.var->ty) == IT_W && p.var->ty->kind != Type::Struct;
      if (!ok)
        errorAt(g->loc, "'%s' must take and return words", M.syscallFn);
      return g;
    }
    errorAt(l, "system calls need the runtime function '%s' on this target", M.syscallFn);
    return nullptr;
  }
  // the low word of a wider integer
  Inst* toWord(Inst* v) { return !isWideTy(v->ty) ? v : isC(v) ? cnst(v->imm)
                                                               : conv(Op::Trunc64, v, IT_W, false); }

  // canonical register form of a narrow integer: sign or zero extended
  RIVR_NOINLINE Inst* normBits(Inst* v, u32 bits, bool sign) {
    if (bits >= M.wordBits)
      return v;
    Op op = sign ? Op::SExt : Op::ZExt;
    if (isC(v))
      return cnst(extConst(v->imm, bits, sign));
    if (v->op == op && v->imm <= bits)
      return v;
    if (sign && v->op == Op::ZExt && v->imm < bits)
      return v;
    if (!sign && (v->op == Op::RotL || v->op == Op::RotR) && v->imm <= bits)
      return v;
    if (v->op == Op::Load && (v->sign == sign ? v->size * 8u <= bits : (!v->sign && v->size * 8u < bits)))
      return v;
    if (v->op == Op::And && isC(v->args[1])) {
      u32 lim = sign ? bits - 1 : bits;
      u64 allowed = lim ? ((1ull << lim) - 1) : 0;
      if (((u64)v->args[1]->imm & ~allowed) == 0)
        return v;
    }
    if ((isCmp(v->op) || isFCmp(v->op)) && (!sign || bits > 1))
      return v;
    // an address within an object
    if (v->op == Op::Add && v->ptr && v->noOvf && bits == M.ptrBits && sign == M.ptrSigned)
      return v;
    return vnEmit(op, v, nullptr, IT_W, bits);
  }
  static bool isAddr(Type* t) { return t->kind == Type::Ptr || t->kind == Type::Fn; }
  Inst* norm(Inst* v, Type* t) {
    return t->isInt() ? normBits(v, t->bits, t->sign) : isAddr(t) ? normBits(v, M.ptrBits, M.ptrSigned)
                                                                  : v;
  }
  // the address v as an access needs it: modulo 2^ptrBits
  Inst* place(Inst* v) { return M.ptrBits < M.wordBits && (v->op == Op::ZExt || v->op == Op::SExt) && v->imm >= M.ptrBits ? v->args[0] : v; }
  // base + off as a pointer; exact: neither leaves the address space
  RIVR_NOINLINE Inst* pointer(Inst* base, Inst* off, bool exact, u32 bound = 0) {
    bool narrow = M.ptrBits < M.wordBits;
    if (narrow && isC(off))
      off = cnst(extConst(off->imm, M.ptrBits, true));
    u32 id = f->nextId;
    Inst* p = bin(Op::Add, base, off, bound);
    if (p->op == Op::Add)
      p->ptr = true;
    if (!narrow || isC(p) || !exact)
      return normBits(p, M.ptrBits, M.ptrSigned);
    if (p->op == Op::Add && p->id >= id)
      p->noOvf = true;
    return p;
  }

  Inst* ext(Op op, Inst* v, u32 bits) { return vnEmit(op, v, nullptr, IT_W, bits); }
  bool rvU32(Type* t) { return M.abiExt == ABI_EXT_SEXT32 && t->isInt() && !t->sign && t->bits == 32 && M.wordBits == 64; }
  static bool half(Type* t) { return t->isFloat() && t->bits == 16; }
  // a narrow argument or result in the calling convention's form to rivr's
  // (f16 passes as its bits in a word)
  RIVR_NOINLINE Inst* fromAbi(Inst* v, Type* t) {
    if (half(t))
      return conv(Op::Bitcast, v, IT_F16, false);
    if (rvU32(t))
      return ext(Op::ZExt, v, 32);
    // pointers narrower than registers are passed extended as rivr's values
    if (M.abiExt != ABI_EXT_NONE || isAddr(t))
      return v;
    if (t->kind == Type::Bool)
      return ext(Op::ZExt, v, 8);
    return norm(v, t);
  }
  RIVR_NOINLINE Inst* toAbi(Inst* v, Type* t) {
    if (half(t))
      return conv(Op::Bitcast, v, IT_W, false);
    return rvU32(t) ? ext(Op::SExt, v, 32) : v;
  }

  RIVR_NOINLINE void edge(Block* from, Block* to) {
    from->succs.push(to);
    to->preds.push(from);
  }
  RIVR_NOINLINE void br(Block* t) {
    Inst* i = emit(Op::Br);
    i->ty = IT_VOID;
    i->tgt[0] = t;
    edge(cur, t);
  }
  Vec<Block*> foldedTo;  // by block: the way a constant condition does not take
  // expect: c is expected to be 1 true, 2 false (nine times out of ten)
  RIVR_NOINLINE void condbr(Inst* c, Block* t, Block* e, u8 expect = 0) {
    if (isC(c)) {
      if (foldedTo.n <= cur->id)
        foldedTo.resize(cur->id + 1);
      foldedTo[cur->id] = c->imm ? e : t;
      br(c->imm ? t : e);
      return;
    }
    Inst* i = emit(Op::CondBr, c);
    i->ty = IT_VOID;
    i->aux = expect ? expect == 1 ? 901 : 101 : 0;
    i->tgt[0] = t;
    i->tgt[1] = e;
    edge(cur, t);
    edge(cur, e);
  }

  // --- SSA construction ---
  static Inst* res(Inst* v) {
    while (v->op == Op::Phi && v->fwd)
      v = v->fwd;
    return v;
  }
  // phis only go in at this end, so they are the block's first instructions:
  // a binary search (a block of many variables' phis made a scan quadratic)
  RIVR_NOINLINE static u32 phiEnd(Block* b) {
    u32 lo = 0, hi = b->insts.n;
    while (lo < hi) {
      u32 mid = lo + (hi - lo) / 2;
      if (b->insts[mid]->op == Op::Phi)
        lo = mid + 1;
      else
        hi = mid;
    }
    return lo;
  }
  // --- debug info, only with -g ---
  RIVR_NOINLINE u32 dbgType(Type* t) {
    t = t->code();
    if (t->dbgIndex)
      return t->dbgIndex - 1;
    if (t->vol) {
      u32 e = dbgType(t->plain());
      DbgType d;
      d.kind = DbgType::Volatile;
      d.elem = e;
      M.dbgTypes.push(std::move(d));
      t->dbgIndex = M.dbgTypes.n;
      return t->dbgIndex - 1;
    }
    if (t->ed) {
      DbgType d;
      d.kind = DbgType::Enum;
      d.name = t->ed->name;
      d.size = (u32)t->size();
      for (EnumItem& it : t->ed->items)
        d.members.push(DbgMember{it.name, 0, (u64)it.v});
      M.dbgTypes.push(std::move(d));
      t->dbgIndex = M.dbgTypes.n;
      return t->dbgIndex - 1;
    }
    // a function value: a pointer to its subroutine type
    if (t->kind == Type::Fn) {
      DbgType fd;
      fd.kind = DbgType::Function;
      if (t->elem->kind != Type::Void) {
        fd.elem = dbgType(t->elem);
        fd.count = 1;
      }
      for (Type* p : t->params)
        fd.members.push(DbgMember{0, dbgType(p), 0});
      M.dbgTypes.push(std::move(fd));
      DbgType d;
      d.kind = DbgType::Pointer;
      d.elem = M.dbgTypes.n - 1;
      d.size = (u32)t->size();
      M.dbgTypes.push(std::move(d));
      t->dbgIndex = M.dbgTypes.n;
      return t->dbgIndex - 1;
    }
    if (t->kind == Type::Struct) {
      // the index first: members may point back to the struct
      M.dbgTypes.add();
      t->dbgIndex = M.dbgTypes.n;
      Vec<DbgMember> ms;
      const StructDecl& sd = *t->sd;
      for (const Field& fl : sd.fields)
        if (!sd.bitFields.n || fl.ty->kind != Type::Int || *S(fl.name))
          ms.push(DbgMember{fl.name, dbgType(fl.ty), fl.off});
      for (const BitField& x : sd.bitFields)
        ms.push(DbgMember{x.name, dbgType(x.ty), x.bit, x.bits});
      if (sd.bitFields.n)
        msort(ms, [](const DbgMember& a, const DbgMember& b) { return a.off * (a.bits ? 1 : 8) < b.off * (b.bits ? 1 : 8); });
      DbgType& d = M.dbgTypes[t->dbgIndex - 1];
      d.kind = t->sd->isUnion ? DbgType::Union : DbgType::Struct;
      d.name = t->sd->name;
      d.size = (u32)t->size();
      d.count = sd.state != 2;
      d.members = std::move(ms);
      return t->dbgIndex - 1;
    }
    DbgType d;
    if (t->kind == Type::Ptr || t->kind == Type::Array) {
      d.kind = t->kind == Type::Ptr ? DbgType::Pointer : DbgType::Array;
      d.elem = dbgType(t->elem);
      d.count = t->len;
    } else {
      d.name = strtab.intern(typeName(t));
      d.encoding = t->kind == Type::Bool ? 0x02 : t->isFloat() ? 0x04
                                              : t->sign        ? 0x05
                                                               : 0x07;
    }
    d.size = (u32)t->size();
    M.dbgTypes.push(std::move(d));
    t->dbgIndex = M.dbgTypes.n;
    return t->dbgIndex - 1;
  }
  bool described(u32 v) { return M.debug && v < fn->vars.n && !fn->vars[v]->mem && fn->vars[v]->name; }
  // the bytes of a variable in one register, 0 for others
  u8 dbgSize(u32 v) {
    u64 n = fn->vars[v]->ty->size();
    return n <= M.wordBits / 8 ? (u8)n : 0;
  }
  // the variable v has the value val from here on
  RIVR_NOINLINE void dbgValue(u32 v, Inst* val) {
    if (!described(v))
      return;
    Inst* d = emit(Op::DbgValue, val);
    d->ty = IT_VOID;
    d->imm = v;
    d->size = dbgSize(v);
  }
  // the marker of a phi follows the phis of its block
  RIVR_NOINLINE void dbgPhi(u32 v, Block* b, Inst* phi) {
    if (!described(v))
      return;
    Inst* d = mk(Op::DbgValue, b);
    d->ty = IT_VOID;
    d->imm = v;
    d->size = dbgSize(v);
    addArg(d, phi);
    b->insts.insert(phiEnd(b), d);
  }

  RIVR_NOINLINE Inst* newPhi(Block* b, u8 ty) {
    Inst* p = mk(Op::Phi, b);
    p->ty = ty;
    b->insts.insert(phiEnd(b), p);
    return p;
  }
  RIVR_NOINLINE Inst* undef(Block* b, u8 ty) {
    Inst* i = mk(Op::Const, b);
    i->ty = ty;
    b->insts.insert(phiEnd(b), i);
    return i;
  }
  // SSA construction state (reused across functions)
  struct DefEnt {
    u64 key;
    Inst* val;
  };
  Vec<DefEnt> defTab;
  u32 defCount = 0;
  Vec<Vec<Pair<u32, Inst*>>> incomplete;
  RIVR_NOINLINE void ssaReset() {
    defCount = 0;
    if (!defTab.n)
      defTab.resize(64);
    else if (defTab.n > 256)
      defTab.resize(256);
    defTab.fill(DefEnt{0, nullptr});
    for (u32 k = 0; k < incomplete.n; k++)
      incomplete[k].clear();
    for (u32 k = 0; k < defSeq.n; k++)
      defSeq[k].clear();
    regionOf.clear();
    defs = 0;
  }
  // a construct's join has its entry's values of the variables it does not assign
  // (Brandis and Moessenboeck 1994): reads skip the construct, no phis there
  struct Region {
    Block* entry;
    u32 from, to;  // the definitions numbered in (from, to] are the construct's
  };
  Vec<Region> regionOf;  // by join block id
  Vec<Vec<u32>> defSeq;  // by variable: the numbers of its definitions
  u32 defs = 0;
  void region(Block* entry, u32 from, Block* join) {
    if (regionOf.n <= join->id)
      regionOf.resize(join->id + 1);
    regionOf[join->id] = Region{entry, from, defs};
  }
  bool assignedIn(u32 v, const Region& r) {
    if (v >= defSeq.n)
      return false;
    const Vec<u32>& s = defSeq[v];
    u32 lo = 0, hi = s.n;
    while (lo < hi) {
      u32 mid = lo + (hi - lo) / 2;
      if (s[mid] <= r.from)
        lo = mid + 1;
      else
        hi = mid;
    }
    return lo < s.n && s[lo] <= r.to;
  }
  RIVR_NOINLINE static u32 defHash(u64 k) {
    k ^= k >> 33;
    k *= 0xff51afd7ed558ccdull;
    k ^= k >> 33;
    return (u32)k;
  }
  RIVR_NOINLINE void defGrow() {
    u32 n = defTab.n * 2, mask = n - 1;
    Vec<DefEnt> nxt;
    nxt.assign(n, DefEnt{0, nullptr});
    for (const DefEnt& e : defTab) {
      if (!e.val)
        continue;
      u32 s = defHash(e.key) & mask;
      while (nxt[s].val)
        s = (s + 1) & mask;
      nxt[s] = e;
    }
    defTab = std::move(nxt);
  }
  RIVR_NOINLINE void writeVar(u32 v, Block* b, Inst* val) {
    if (defSeq.n <= v)
      defSeq.resize(v + 1);
    defSeq[v].push(++defs);
    setDef(v, b, val);
  }
  RIVR_NOINLINE void setDef(u32 v, Block* b, Inst* val) {
    if (defCount * 2 >= defTab.n)
      defGrow();
    u64 key = ((u64)b->id << 32) | v;
    u32 mask = defTab.n - 1, s = defHash(key) & mask;
    while (defTab[s].val) {
      if (defTab[s].key == key) {
        defTab[s].val = val;
        return;
      }
      s = (s + 1) & mask;
    }
    defTab[s] = DefEnt{key, val};
    defCount++;
  }
  RIVR_NOINLINE Inst* readVar(u32 v, Block* b) {
    u64 key = ((u64)b->id << 32) | v;
    u32 mask = defTab.n - 1, s = defHash(key) & mask;
    while (defTab[s].val) {
      if (defTab[s].key == key)
        return res(defTab[s].val);
      s = (s + 1) & mask;
    }
    return readVarRec(v, b);
  }
  RIVR_NOINLINE Inst* readVarRec(u32 v, Block* b) {
    Inst* val;
    if (!b->sealed) {
      val = newPhi(b, varTy[v]);
      if (incomplete.n <= b->id)
        incomplete.resize(b->id + 1);
      incomplete[b->id].push(makePair(v, val));
      dbgPhi(v, b, val);
    } else if (b->id < regionOf.n && regionOf[b->id].entry && !assignedIn(v, regionOf[b->id])) {
      val = readVar(v, regionOf[b->id].entry);
    } else if (b->preds.n == 1) {
      val = readVar(v, b->preds[0]);
    } else if (b->preds.n == 0) {
      val = undef(b, varTy[v]);
    } else {
      val = newPhi(b, varTy[v]);
      dbgPhi(v, b, val);
      setDef(v, b, val);
      val = addPhiOperands(v, val);
    }
    setDef(v, b, val);
    return val;
  }
  Inst* addPhiOperands(u32 v, Inst* phi) {
    for (u32 k = 0; k < phi->bb->preds.n; k++)
      addArg(phi, readVar(v, phi->bb->preds[k]));
    return tryRemoveTrivialPhi(phi);
  }
  RIVR_NOINLINE Inst* tryRemoveTrivialPhi(Inst* phi) {
    Inst* same = nullptr;
    for (Inst* op : phi->args) {
      op = res(op);
      if (op == same || op == phi)
        continue;
      if (same)
        return phi;
      same = op;
    }
    if (!same)
      same = undef(phi->bb, phi->ty);
    u32 base = phiWork.n;
    for (Inst* u : phi->users)
      if (u != phi && u->op == Op::Phi && !u->dead)
        phiWork.push(u);
    u32 end = phiWork.n;
    for (Inst* a : phi->args)
      removeUser(a, phi);
    phi->args.clear();
    replaceAllUses(phi, same);
    phi->fwd = same;
    phi->dead = true;
    irEpoch++;
    for (u32 k = base; k < end; k++)
      if (!phiWork[k]->dead)
        tryRemoveTrivialPhi(phiWork[k]);
    phiWork.resize(base);
    // what a phi removed just now for being trivial too was replaced by
    return res(same);
  }
  RIVR_NOINLINE void seal(Block* b) {
    if (b->id < incomplete.n) {
      for (u32 k = 0; k < incomplete[b->id].n; k++) {
        auto p = incomplete[b->id][k];
        addPhiOperands(p.first, p.second);
      }
      incomplete[b->id].clear();
    }
    b->sealed = true;
  }

  // --- memory ---
  RIVR_NOINLINE Inst* slotAddr(Var* v) {
    if (v->asmLabel)
      return vnEmit(Op::Func, nullptr, nullptr, IT_W, idOf(v->asmLabel));
    if (v->global)
      return vnEmit(Op::Global, nullptr, nullptr, IT_W, idOf(v));
    return v->inRet ? sretPtr : slotAt(slotOf[v->id]);
  }
  Inst* slotAt(u32 slot) { return vnEmit(Op::Slot, nullptr, nullptr, IT_W, slot); }

  // --- calling convention (comp/abi.cc) ---
  Vec<AbiSig> sigs;
  Vec<u8> sigDone;
  Inst* sretPtr = nullptr;  // the hidden result pointer of this function

  // a long double in halves, and IA-64's by its slots, passes as an aggregate of 16 bytes
  bool halves(Type* t) const { return t->kind == Type::Float && t->bits > 64 && (M.longDouble >= RF_QUAD || M.cc == CC_IA64); }
  bool aggregate(Type* t) const { return t->kind == Type::Struct || halves(t); }
  RIVR_NOINLINE void abiArg(Type* t, AbiArg& a) {
    if (t->kind == Type::Struct && t->sd->transparent && t->sd->fields.n) {
      abiArg(t->sd->fields[0].ty, a);
      return;
    }
    if (halves(t)) {
      a.size = 16;
      a.align = a.natAlign = M.longDouble == RF_IBM ? 8 : 16;
      a.extended = true;
      a.dots = t == types.tquadarg;
      abiLeaves(t, M.cc, 0, a, 1);
      return;
    }
    if (t->kind == Type::Struct) {
      abiAggregate(t, M.cc, a);
      a.dots = t->sd->variadic;
      return;
    }
    a.ty = t->kind == Type::Void ? (u8)IT_VOID : t->isFloat() && t->bits == 16 ? (u8)IT_W
                                                                               : ity(t);
    a.ptr = t->kind == Type::Ptr || t->kind == Type::Fn;
    a.count = t == types.tcount;
    a.size = t->kind == Type::Void ? 0 : (u32)t->size();
  }
  RIVR_NOINLINE AbiSig& sigOf(Func* g) {
    if (g->index == ~0u)
      return noSig;
    idOf(g);
    if (sigs.n < mod.funcs.n) {
      sigs.resize(mod.funcs.n);
      sigDone.resize(mod.funcs.n);
    }
    AbiSig& s = sigs[g->index];
    if (sigDone[g->index])
      return s;
    sigDone[g->index] = 1;
    bool mainVoid = g->ret->kind == Type::Void && std::string_view(S(g->name)) == "main";
    signature(g->ty, mainVoid, s, g->variadic || g->ty->variadic);
    if (g->regparm && !g->variadic && !g->variant) {
      bool mem = s.sret;
      for (Type* p : g->ty->params)
        mem |= p->kind == Type::Struct;
      if (mem)
        errorAt(g->loc, "structures of a 'regparm' function are not supported yet");
      i386Regs(s, g->regparm, true);
    }
    // 'fn cdecl' where the functions pop their arguments: the caller does
    if (g->cConv && M.cc == CC_I386 && M.pe)
      s.pop = 0;
    return s;
  }
  RIVR_NOINLINE void signature(Type* ft, bool retWord, AbiSig& s, bool variadic) {
    Vec<AbiArg> ps;
    for (Type* p : ft->params) {
      abiArg(p, ps.add());
      if (M.cc == CC_AVR32)
        ps.back().dots = ps.n > ft->named;
    }
    AbiArg r;
    if (retWord)
      r.ty = IT_W;
    else
      abiArg(ft->elem, r);
    abiSignature(M, ps, r, s, variadic);
    // conventions whose words hold anything above a narrow integer (psABI
    // x86-64, AAPCS64): both sides extend from 32 bits, which C compilers' callees read
    if (M.cc != CC_SYSV_X64 && M.cc != CC_MS_X64 && M.cc != CC_AAPCS64)
      return;
    auto lowBits = [](Type* t) { return (u8)((t->isInt() || t->kind == Type::Bool) && t->bits <= 32 ? 32 : 0); };
    if (!retWord && ft->elem && !s.sret)
      s.retBits = lowBits(ft->elem);
    if (s.sret)
      s.argBits.push((u8)0);
    for (u32 k = 0; k < ft->params.n; k++)
      for (u32 q = 0; q < s.params[k].pieces.n; q++)
        s.argBits.push(lowBits(ft->params[k]));
  }
  RIVR_NOINLINE static void callSig(AbiSig& s, CallSig& c) {
    for (ArgLoc& l : s.locs)
      c.locs.push(l);
    for (ArgLoc& l : s.rets)
      c.rets.push(l);
    for (u32 x : s.locFirst)
      c.locFirst.push(x);
    if (s.retPtr)
      c.retTy.push(IT_W);
    for (const AbiPiece& p : s.ret.pieces)
      c.retTy.push(p.ty);
    for (u8 x : s.argBits)
      c.argBits.push(x);
    c.retBits = s.retBits;
    c.argStack = s.argStack;
    c.named = s.named;
    c.pop = s.pop;
    c.ngr = s.ngr;
    c.nfr = s.nfr;
  }
  // the signature of calls through a function type, its locations in
  // M.sigs; arena allocated, nested calls add more while one is in use
  Vec<AbiSig*> typeSigs;
  Vec<Type*> sigTypes;  // with one
  RIVR_NOINLINE u32 sigOfType(Type* ft) {
    ft = ft->code();
    if (!ft->sigIndex) {
      AbiSig& s = *M.A.make<AbiSig>();
      typeSigs.push(&s);
      signature(ft, false, s, ft->variadic);
      if ((ft->cConv || ft->variadic) && M.cc == CC_I386 && M.pe)
        s.pop = 0;
      CallSig& cs = M.sigs.add();
      callSig(s, cs);
      cs.variadic = ft->variadic;
      ft->sigIndex = M.sigs.n;
      sigTypes.push(ft);
    }
    return ft->sigIndex - 1;
  }
  // the va_list at ap for the arguments behind the named ones
  RIVR_NOINLINE void vaStart(Inst* ap) {
    const VaDesc& d = *vaDesc(M.cc, M.macho);
    const AbiSig& s = sigOf(fn);
    auto area = [&](Op op, i64 off) { return vnEmit(op, nullptr, nullptr, IT_W, off); };
    AbiPiece x{IT_W, (u8)(M.ptrBits / 8), false, 0, 0};
    if (!d.tag)
      return storePiece(ap, area(Op::VaStack, s.vaOff), x);
    for (const VaField& v : d.fields) {
      if (!v.name)
        break;
      x.size = v.size ? v.size : (u8)(M.ptrBits / 8);
      x.off = (u32)alignUp(x.off, x.size);
      Inst* val = v.from == VA_STACK   ? area(Op::VaStack, v.add ? v.add : s.vaOff)
                  : v.from >= VA_SAVED ? area(Op::VaSaved, v.add + v.mul * (v.from == VA_SAVED_FLOATS ? s.nfr : s.ngr))
                                       : cnst(v.add + v.mul * (v.from == VA_INTS ? s.ngr : s.nfr));
      storePiece(ap, val, x);
      x.off += x.size;
    }
  }
  // a vector operand of inline assembly; one of 8 bytes is a double's register
  AbiPiece asmVector(Type* t) {
    return AbiPiece{t->size() == 8 ? (u8)IT_F64 : vecTy(t), (u8)t->size(), false, 0, 0};
  }
  // a piece of the aggregate at a, and back
  RIVR_NOINLINE Inst* loadPiece(Inst* a, const AbiPiece& x) {
    memSync();
    memReadAll();
    if (isVecTy(x.ty))
      return vecAccess(x.off ? bin(Op::Add, a, cnst(x.off)) : a, x.ty, x.size);
    Inst* i = emit(Op::Load, x.off ? bin(Op::Add, a, cnst(x.off)) : a);
    i->size = x.ty == IT_W && (!x.size || x.size > M.wordBits / 8) ? (u8)(M.wordBits / 8) : x.size;
    i->sign = x.sign;
    i->ty = x.ty;
    return x.shift ? bin(Op::ShrL, i, cnst(x.shift)) : i;
  }
  RIVR_NOINLINE void storePiece(Inst* a, Inst* v, const AbiPiece& x) {
    if (isVecTy(x.ty)) {
      memSync();
      vecAccess(x.off ? bin(Op::Add, a, cnst(x.off)) : a, x.ty, x.size, v);
      mem.clear();
      return;
    }
    if (x.shift)
      v = bin(Op::Shl, v, cnst(x.shift));
    u8 sz = x.ty == IT_W && (!x.size || x.size > M.wordBits / 8) ? (u8)(M.wordBits / 8) : x.size;
    store(x.off ? bin(Op::Add, a, cnst(x.off)) : a, v, sz);
  }
  // a value as another type of the same bits (a float in an integer register)
  RIVR_NOINLINE Inst* bits(Inst* v, u8 ty, u32 size) {
    if (isFloatTy(v->ty) != isFloatTy(ty)) {
      u8 ft = isFloatTy(v->ty) ? v->ty : ty;
      u8 it = isFloatTy(v->ty) ? ty : v->ty;
      if (ft != IT_F128 && floatBits(ft) == size * 8 &&
          ((size * 8 <= M.wordBits && it == IT_W) || (size == 8 && M.wordBits == 32 && it == IT_I64)))
        return conv(Op::Bitcast, v, ty, false);
    }
    Inst* a = slotAt(newSlot(types.tu64));
    store(a, v, size);
    AbiPiece x{ty, (u8)size, false, 0, 0};
    return loadPiece(a, x);
  }
  // the pieces of an argument of type t from expression e
  RIVR_NOINLINE void argPieces(Expr* e, Type* t, const AbiPart& p, Vec<Inst*>& out) {
    if (!aggregate(t)) {
      Inst* v = toAbi(rval(e), t);
      const AbiPiece& x = p.pieces[0];
      out.push(x.ty != v->ty ? bits(v, x.ty, x.size) : v);
      return;
    }
    // a copy: by reference, or loaded in pieces within its padded slot
    u32 sl = newSlot(t);
    Inst* tmp = slotAt(sl);
    if (halves(t))
      store(tmp, rval(e), t, typeClass(t));
    else
      storeStruct(tmp, e, t, f->slots[sl].align);
    if (Func* dtor = fn->cxx || halves(t) ? nullptr : t->plain()->sd->dtor) {
      TempDtor td{dtor, tmp, defers.n};
      td.arg = true;
      tempDtors.push(td);
    }
    if (p.indirect) {
      out.push(tmp);
      return;
    }
    for (const AbiPiece& x : p.pieces)
      out.push(loadPiece(tmp, x));
  }
  // the call is made: the arguments above 'from' are the callee's
  void dropArgs(u32 from) {
    u32 n = from;
    for (u32 k = from; k < tempDtors.n; k++)
      if (!tempDtors[k].arg)
        tempDtors[n++] = tempDtors[k];
    tempDtors.resize(n);
  }
  // result k of the results mt at src
  Inst* result(Inst* src, Type* mt, u32 k) {
    const Field& fl = mt->sd->fields[k];
    return load(fl.off ? bin(Op::Add, src, cnst((i64)fl.off)) : src, fl.ty, typeClass(fl.ty));
  }
  // a new scalar variable v with its first value
  RIVR_NOINLINE void bind(Var* v, Inst* val) {
    if (v->mem) {
      varSlot(v);
      store(slotAddr(v), val, v->ty, typeClass(v->ty));
    } else {
      writeVar(v->id, cur, val);
      dbgValue(v->id, val);
    }
  }
  // return g(); of the same several results in registers: its pieces
  // passed on, after the defers
  RIVR_NOINLINE bool retCall(Expr* e) {
    if (!e || e->k != EK::Call || !e->ty->sd->multi || sigOf(fn).sret)
      return false;
    u32 tm = tempDtors.n;
    Vec<Inst*> vs;
    call(e, &vs);
    for (u32 k = 0; k < vs.n; k++)
      vs[k] = toAbi(vs[k], fn->ret->sd->fields[k].ty);
    leaveFn(tm, vs);
    return true;
  }
  // the pieces of a returned aggregate at address src
  Vec<Inst*> loadPieces(Inst* src, Type* t, Type* from, bool srcUnion) {
    if (src->op == Op::Slot && t == from && !srcUnion && !t->anyVol() &&
        f->slots[(u32)src->imm].size >= alignUp(t->size(), 8) &&
        f->slots[(u32)src->imm].align >= (t->align() > 8 ? t->align() : 8))
      return retLoaded(src);
    Inst* tmp = slotAt(newSlot(t));
    copyMem(tmp, src, t, from, false, srcUnion);
    return retLoaded(tmp);
  }
  RIVR_NOINLINE void leaveHalves(Inst* v, u32 tm) {
    const u8 tc = typeClass(fn->ret);
    if (sigOf(fn).sret) {
      runTempDtors(tm);
      runDefers(0, nullptr, 0);
      store(sretPtr, v, fn->ret, tc);
      emitRet(sretValue());
      return;
    }
    Inst* tmp = slotAt(newSlot(fn->ret));
    store(tmp, v, fn->ret, tc);
    leaveFn(tm, retLoaded(tmp));
  }
  Vec<Inst*> retLoaded(Inst* tmp) {
    Vec<Inst*> vs;
    for (const AbiPiece& x : sigOf(fn).ret.pieces)
      vs.push(loadPiece(tmp, x));
    return vs;
  }
  RIVR_NOINLINE void retPieces(Inst* src, Type* t, Type* from, bool srcUnion = false) {
    if (sigOf(fn).sret) {
      copyMem(sretPtr, src, t, from, false, srcUnion);
      emitRet(sretValue());
    } else {
      emitRet(loadPieces(src, t, from, srcUnion));
    }
  }
  // the return of the aggregate at tmp (the caller's result may be an object
  // a destructor reads: written last)
  void leaveWith(Inst* tmp, u32 tm) {
    runTempDtors(tm);
    if (out.copied + defers.n > COPIED_DEFERS && !sigOf(fn).sret) {
      leaveFn(tm, loadPieces(tmp, fn->ret, fn->ret, false));
      return;
    }
    out.copied += defers.n;
    runDefers(0, nullptr, 0);
    retPieces(tmp, fn->ret, fn->ret);
  }

  // Vec's limit
  static void zeroImage(Global& g, const Loc& l) {
    if (g.size > 0x80000000u) {
      errorAt(l, "the initialized object is larger than 2 GB");
      exitOnErrors();
    }
    g.data.assign((u32)g.size, 0);
  }
  // the elements of es bytes that x gives (isBytes)
  RIVR_NOINLINE void encodeBytes(Expr* x, u32 gi, u64 at, u64 es) {
    const char* from = S(x->sym) + x->ival;
    u8* to = &M.globals[gi].data[(u32)at + (M.bigEndian ? (u32)es - 1 : 0)];
    for (u64 k = 0; k < x->ty->len; k++)
      to[k * es] = (u8)from[k];
  }
  // the bytes of a constant initializer at g.data[at], in target byte
  // order; addresses are references, linked later
  RIVR_NOINLINE void encode(Expr* e, Type* t, u32 gi, u64 at) {
    if (e->k == EK::ArrayLit) {
      for (u32 k = 0; k < e->args.n; k++) {
        Expr* x = e->args[k];
        u64 es = t->elem->size(), to = at + litPlace(e, k) * es;
        if (isBytes(x))
          encodeBytes(x, gi, to, es);
        else
          encode(x, t->elem, gi, to);
      }
      return;
    }
    if (e->k == EK::StructLit) {
      Slice<Field> fs = t->plain()->sd->fields;
      for (u32 k = 0; k < e->args.n; k++)
        if (e->args[k])
          encode(e->args[k], fs[k].ty, gi, at + fs[k].off);
      return;
    }
    if (e->k == EK::Addr) {
      Func* fn = e->fn ? e->fn : e->var ? e->var->asmLabel
                                        : nullptr;
      if (e->fn)
        addressed(e);
      u32 idx = fn ? idOf(fn) : e->var ? idOf(e->var)
                                       : strIndex(e->sym);
      M.globals[gi].refs.push(GlobalRef{(u32)at, fn != nullptr, idx, (i64)e->ival});
      return;
    }
    Vec<u8>& out = M.globals[gi].data;
    u64 v = e->k == EK::Int && e->neg ? 0 - e->ival : e->ival;
    u64 high = 0;
    if (e->k == EK::Float && e->sym)
      memcpy(&high, S(e->sym), sizeof high);
    const bool extended = e->k == EK::Float && t->plain()->bits > 64;
    const u32 n = (u32)t->size();
    for (u32 j = 0; j < n; j++) {
      const u32 b = extended ? realByte(M.longDouble, n, j, M.bigEndian) : M.bigEndian ? n - 1 - j
                                                                                       : j;
      out[at + j] = (u8)((b < 8 ? v : high) >> (8 * (b % 8)));
    }
  }
  // the element that value k of an ArrayLit is for
  static u64 litPlace(Expr* e, u32 k) { return e->names.n ? e->names[k] : k; }
  static bool isBytes(Expr* x) { return x->k == EK::Str && x->ty->kind == Type::Array; }
  static u64 litEnd(Expr* e) {
    if (!e->args.n)
      return 0;
    Expr* x = e->args[e->args.n - 1];
    return litPlace(e, e->args.n - 1) + (isBytes(x) ? x->ty->len : 1);
  }
  // the end of the elements given for a flexible array member, or 0
  static u64 flexEnd(Expr* e) {
    if (e->k != EK::StructLit || !e->args.n || !e->args[e->args.n - 1])
      return 0;
    const Field& f = e->ty->plain()->sd->fields[e->args.n - 1];
    Expr* x = e->args[e->args.n - 1];
    u64 n = x->k == EK::ArrayLit && !f.ty->len ? litEnd(x) * f.ty->elem->size() : flexEnd(x);
    return n ? f.off + n : 0;
  }
  RIVR_NOINLINE static bool hasAddr(Expr* e) {
    if (e->k == EK::Addr)
      return true;
    if (e->k == EK::ArrayLit || e->k == EK::StructLit)
      for (Expr* x : e->args)
        if (x && hasAddr(x))
          return true;
    return false;
  }
  // module variables: const ones read-only (relocated with addresses),
  // initialized ones writable, the rest zeroed; numbered first, as data may
  // hold the address of a later one
  RIVR_NOINLINE void globals(Module& m) {
    for (Stmt* s : m.globals)
      if (s->var) {
        s->var->id = M.globals.n;
        M.globals.add();
      }
    // the uses of a weak definition in an object are of an external one, as those of functions
    const u32 weakFirst = M.globals.n;
    for (Stmt* s : m.globals)
      if (s->var && s->var->replaceable && !s->var->undef && mod.object)
        M.globals.add();
    u32 weakDef = weakFirst;
    for (const auto& c : m.copies)
      c.first->id = c.second->id;
    for (Stmt* s : m.globals) {
      Var* v = s->var;
      if (!v)
        continue;
      u32 id = v->id;
      u64 sz = v->ty->size(), end = s->e ? flexEnd(s->e) : 0;
      sz = end > sz ? end : sz;
      const bool ownDef = v->replaceable && !v->undef && mod.object;
      if (ownDef) {
        Global& use = M.globals[id];
        use.name = v->name;
        use.exported = use.weak = use.undef = true;
        use.tls = v->tls;
        use.size = sz;
        id = weakDef++;
      }
      {
        Global& g = M.globals[id];
        g.name = v->name;
        g.section = v->section;
        g.align = v->align > v->ty->align() ? v->align : v->ty->align();
        g.exported = v->pub;
        g.weak = v->weak;
        g.keep = v->keep || ownDef;
        g.hidden = v->hidden;
        g.undef = v->undef;
        g.tls = v->tls;
        g.size = sz;
        if (v->tls)
          g.sect = s->e ? Global::TDATA : Global::TBSS;
        else
          g.sect = !v->mut ? (s->e && hasAddr(s->e) ? Global::RELRO : Global::RODATA) : s->e ? Global::DATA
                                                                                             : Global::BSS;
        if (g.sect != Global::BSS && g.sect != Global::TBSS)
          zeroImage(g, v->loc);
      }
      if (M.globals[id].sect != Global::BSS && M.globals[id].sect != Global::TBSS && s->e)
        encode(s->e, v->ty, id, 0);
      if (M.debug) {
        DbgGlobal d{v->name, dbgType(v->ty), v->loc, id};
        Expr* c = v->value;
        if (c && (c->k == EK::Int || c->k == EK::Float || c->k == EK::Bool)) {
          d.constSize = (u8)sz;
          d.value = c->neg ? 0 - c->ival : c->ival;
        }
        M.dbgGlobals.push(d);
      }
    }
  }
  // a value of t into memory at a (aligned to al); of a literal the values
  // given, the elements and fields left out zeroed
  RIVR_NOINLINE void storeLit(Inst* a, Expr* e, Type* t, u32 al, bool dstUnion = false) {
    auto at = [&](u64 o) { return o ? bin(Op::Add, a, cnst((i64)o)) : a; };
    Type* p = t->plain();
    bool vol = t->anyVol();
    if (e->k == EK::ArrayLit) {
      u64 es = p->elem->size();
      if (e->names.n) {
        zeroRange(a, 0, p->size(), al, vol);
        for (u32 k = 0; k < e->args.n; k++) {
          u64 off = litPlace(e, k) * es;
          if (isBytes(e->args[k])) {
            Type* run = types.array(p->elem->unqual(), e->args[k]->ty->len);
            u32 gi = M.globals.n;
            Global& g = M.globals.add();
            g.name = strtab.internf(".Lbytes%u", gi);
            g.align = run->align();
            g.size = run->size();
            g.data.assign((u32)g.size, 0);
            encodeBytes(e->args[k], gi, 0, es);
            Inst* from = vnEmit(Op::Global, nullptr, nullptr, IT_W, gi);
            copyMem(at(off), from, run, run, dstUnion);
            continue;
          }
          storeLit(at(off), e->args[k], p->elem, subAlign(al, off), dstUnion);
        }
        return;
      }
      u32 k = 0;
      for (u32 n = 0; n < e->args.n; k = ++n) {
        while (n < e->args.n && allZero(e->args[n]))
          n++;
        zeroRange(a, k * es, n * es, al, vol);
        if (n < e->args.n)
          storeLit(at(n * es), e->args[n], p->elem, subAlign(al, n * es), dstUnion);
      }
      zeroRange(a, e->args.n * es, p->size(), al, vol);
      return;
    }
    if (e->k == EK::StructLit) {
      // runs of fields left out, the padding within them too; a union's
      // bytes past the field given
      Slice<Field> fs = p->sd->fields;
      u64 lo = 0, hi = p->sd->isUnion ? p->size() : 0;
      for (u32 k = 0; k < fs.n; k++) {
        if (p->sd->isUnion) {
          if (e->args[k]) {
            storeLit(a, e->args[k], fs[k].ty, al, true);
            lo = fs[k].ty->size();
          }
          continue;
        }
        if (!e->args[k]) {
          if (lo == hi)
            lo = fs[k].off;
          hi = fs[k].off + fs[k].ty->size();
          continue;
        }
        zeroRange(a, lo, hi, al, vol);
        lo = hi = 0;
        storeLit(at(fs[k].off), e->args[k], fs[k].ty, subAlign(al, fs[k].off), dstUnion);
      }
      zeroRange(a, lo, hi, al, vol);
      return;
    }
    if (p->kind == Type::Struct || p->kind == Type::Array) {
      storeStruct(a, e, t, al, dstUnion);
      return;
    }
    store(a, rval(e), t, dstUnion ? (u8)TC_ANY : typeClass(t), al);
  }
  static u32 subAlign(u32 al, u64 off) {
    while (off % al)
      al /= 2;
    return al;
  }
  // zeros over [lo, hi) of a (aligned to al): the widest aligned stores, a
  // loop over a long run of words
  RIVR_NOINLINE void zeroRange(Inst* a, u64 lo, u64 hi, u32 al, bool vol) {
    u32 wb = M.wordBits / 8;
    while (lo < hi) {
      Inst* p = lo ? bin(Op::Add, a, cnst((i64)lo)) : a;
      if (!vol && (hooks || (hi - lo > 64 && wantMemOp(M, Op::MemSet, (i64)(hi - lo))))) {
        memSync();
        mem.clear();
        Inst* z = cnst(0);
        Inst* n = cnst((i64)(hi - lo));
        Inst* m = emit(Op::MemSet, p, z);
        addArg(m, n);
        m->ty = IT_VOID;
        break;
      }
      bool any = !vol && (M.features & FT_MISALIGNED);
      u32 s = wb;
      while (s > 1 && ((!any && (M.accessAlign(s) > al || lo % M.accessAlign(s))) || lo + s > hi))
        s /= 2;
      bool mis = M.accessAlign(s) > al || lo % M.accessAlign(s);
      if ((any || s == wb || s == al) && hi - lo > 64) {
        u64 n = (hi - lo) / s * s;
        zeroMem(p, (u32)n, vol, s, mis);
        lo += n;
        continue;
      }
      store(p, cnst(0), s, vol, TC_ANY, mis);
      lo += s;
    }
  }
  // the TypeClass of a scalar access of type t: integers (enums, pointers)
  // and floats by width; bytes and bools access anything
  RIVR_NOINLINE static u8 typeClass(Type* t) {
    u32 n = (u32)t->size();
    if (n < 2 || t->any || !(t->isInt() || t->isFloat() || t->kind == Type::Ptr))
      return TC_ANY;
    return (u8)((t->isFloat() ? TC_FLOAT : TC_INT) + __builtin_ctz(n));
  }
  // of the lvalue e: a union's member (also within its fields and array
  // elements) accesses anything
  RIVR_NOINLINE static bool inUnion(Expr* e) {
    for (Expr* x = e;;) {
      if (x->k == EK::Field) {
        bool ptr = x->a->ty->kind == Type::Ptr;
        Type* c = ptr ? x->a->ty->elem : x->a->ty;
        if (c->sd && c->sd->isUnion)
          return true;
        if (ptr)
          break;
        x = x->a;
      } else if (x->k == EK::Index && x->a->ty->kind == Type::Array) {
        x = x->a;
      } else {
        break;
      }
    }
    return false;
  }
  static u8 lvClass(Expr* e) { return inUnion(e) ? (u8)TC_ANY : typeClass(e->ty); }
  // a volatile access is never forwarded or removed, and nothing is
  // forwarded across it (like a call)
  RIVR_NOINLINE Inst* load(Inst* a, Type* t, u8 tc) {
    memSync();
    u32 size = (u32)t->size(), sl;
    i64 off;
    if (t->vol)
      mem.clear();
    bool known = !t->vol && slotLoc(a, sl, off);
    if (known) {
      for (MemEnt& e : mem) {
        if (e.slot != sl || e.off != off || e.size != size || e.val->ty != ity(t))
          continue;
        // forwarded, so a pending store is not read by this load; a stored
        // narrow value reads back sign or zero extended
        return t->kind == Type::Bool ? normBits(e.val, 8, false) : norm(e.val, t);
      }
      for (MemEnt& e : mem)
        if (overlap(e, sl, off, size))
          e.store = nullptr;
    } else {
      memReadAll();
    }
    Inst* i = emit(Op::Load, place(a));
    i->size = (u8)size;
    i->sign = t->isInt() ? t->sign : isAddr(t) && M.ptrSigned;
    i->ty = ity(t);
    i->vol = t->vol;
    i->tc = tc;
    i->aux = t->align() < t->plain()->align();
    if (known) {
      static constexpr u32 MEM_CAP = 64;
      if (mem.n >= MEM_CAP)
        mem.erase(0);
      mem.push(MemEnt{sl, off, size, i, nullptr});
    }
    return i;
  }
  // of a scalar of type t at an address aligned to al, if less than t
  void store(Inst* a, Inst* v, Type* t, u8 tc, u32 al = ~0u) {
    store(a, v, (u32)t->size(), t->vol, tc, (t->align() < al ? t->align() : al) < t->plain()->align());
  }
  RIVR_NOINLINE void store(Inst* a, Inst* v, u32 size, bool vol = false, u8 tc = TC_ANY, bool misaligned = false) {
    memSync();
    u32 sl;
    i64 off;
    if (vol)
      mem.clear();
    bool known = !vol && slotLoc(a, sl, off);
    if (known) {
      for (u32 k = mem.n; k-- > 0;) {
        MemEnt& e = mem[k];
        if (!overlap(e, sl, off, size))
          continue;
        // overwritten before anything read it
        if (e.store && e.off == off && e.size == size) {
          for (Inst* x : e.store->args)
            removeUser(x, e.store);
          e.store->args.clear();
          e.store->dead = true;
          irEpoch++;
        }
        mem.erase(k);
      }
    } else {
      mem.clear();
    }
    Inst* i = emit(Op::Store, place(a), v);
    i->ty = IT_VOID;
    i->size = (u8)size;
    i->vol = vol;
    i->tc = tc;
    i->aux = misaligned;
    if (known) {
      static constexpr u32 MEM_CAP = 64;
      if (mem.n >= MEM_CAP)
        mem.erase(0);
      mem.push(MemEnt{sl, off, size, v, i});
    }
  }
  u32 addSlot(u32 size, u32 align) {
    f->slots.push(Slot{size, align});
    isVar.push((u8)0);
    return f->slots.n - 1;
  }
  RIVR_NOINLINE u32 newSlot(Type* t, u32 minAlign = 0) {
    // (of an array a constant expression may not read past the end)
    u32 sz = owners && t->kind == Type::Array ? (u32)t->size() : (u32)alignUp(t->size(), 8), al = t->align() > 8 ? t->align() : 8;
    if (minAlign > al)
      al = minAlign;
    if (M.vec.casts && M.vec.align > al && t->kind == Type::Struct && t->size() >= M.vec.align)
      al = M.vec.align;  // (for its vectors, which the unit reads only so aligned)
    u32 sl = addSlot(sz, al);
    if (M.level)
      scoped.push(sl);
    return sl;
  }
  u32 varAlign(Var* v) { return v->inRet ? v->ty->align() : f->slots[slotOf[v->id]].align; }
  RIVR_NOINLINE void varSlot(Var* v) {
    if (v->inRet) {
      dbgValue(v->id, sretPtr);
      return;
    }
    slotOf[v->id] = newSlot(v->ty, v->align);
    isVar.back() = 1;
    if (M.debug)
      f->dbgVars[v->id].slot = (i32)slotOf[v->id];
  }
  // slots of the scopes being lowered end where these are left (-O1, for
  // stack slot coloring): variables with their block, temporaries with
  // their statement (C11 6.2.4)
  Vec<u32> scoped;
  Vec<u32> scopedVars;
  Vec<u8> isVar;  // by slot
  void endVars(u32 from) {
    if (!cur || cur->term())
      return;
    for (u32 j = from; j < scopedVars.n; j++) {
      u32 id = scopedVars[j];
      u8 ty = varTy[id];
      writeVar(id, cur, isFloatTy(ty) ? fcnst(0, ty) : icnst(0, ty));
    }
  }
  RIVR_NOINLINE void endSlots(u32 from, bool temps = false) {
    u32 k = from;
    for (u32 j = from; j < scoped.n; j++) {
      if (temps && isVar[scoped[j]]) {
        scoped[k++] = scoped[j];
        continue;
      }
      Inst* e = emit(Op::SlotEnd);
      e->ty = IT_VOID;
      e->imm = scoped[j];
    }
    if (temps)
      scoped.resize(k);
  }
  // word sized stores, slot sizes are multiples of 8
  RIVR_NOINLINE void zeroMem(Inst* a, u32 size, bool vol, u32 wb, bool mis = false) {
    if (!vol && size > 64 && wantMemOp(M, Op::MemSet, (i64)size)) {
      memSync();
      mem.clear();
      Inst* z = cnst(0);
      Inst* n = cnst((i64)size);
      Inst* m = emit(Op::MemSet, a, z);
      addArg(m, n);
      m->ty = IT_VOID;
      return;
    }
    if (size <= 64) {
      for (u32 o = 0; o < size; o += wb) {
        Inst* p = bin(Op::Add, a, cnst(o));
        Inst* z = cnst(0);
        store(p, z, wb, vol, TC_ANY, mis);
      }
      return;
    }
    // tested at the end: it runs at least once
    u32 iv = newTemp(IT_W);
    writeVar(iv, cur, cnst(0));
    Block *body = newBlock(false), *exit = newBlock(false);
    br(body);
    cur = body;
    Inst* i = readVar(iv, body);
    Inst* o = wb > 1 ? bin(Op::Shl, i, cnst(__builtin_ctz(wb))) : i;
    Inst* _h0 = cnst(0);
    store(bin(Op::Add, a, o), _h0, wb, vol, TC_ANY, mis);
    Inst* q = bin(Op::Add, i, cnst(1));
    writeVar(iv, cur, q);
    condbr(emit(Op::LtU, q, cnst((i64)(size / wb))), body, exit);
    seal(body);
    seal(exit);
    cur = exit;
  }
  RIVR_NOINLINE u32 strIndex(Sym s) {
    if (strGlobal.n <= s)
      strGlobal.resize(s + 1);
    if (!strGlobal[s]) {
      Global& g = M.globals.add();
      g.name = strtab.internf(".Lstr%u", M.globals.n - 1);
      const char* str = strtab.str(s);
      for (u32 k = 0; k < strtab.len(s); k++)
        g.data.push((u8)str[k]);
      g.data.push((u8)0);
      strGlobal[s] = M.globals.n;
      if (owners)
        own(nullptr, s);
    }
    return strGlobal[s] - 1;
  }

  RIVR_NOINLINE Inst* extendedConst(Expr* e) {
    if (!e->ival && !e->sym)
      return fcnst(0, IT_F128);
    u32 gi = M.globals.n;
    Global& g = M.globals.add();
    g.name = strtab.internf(".Lldbl%u", gi);
    g.sect = Global::RODATA;
    g.align = 16;
    g.size = 16;
    g.data.resize(g.size);
    encode(e, e->ty, gi, 0);
    return load(vnEmit(Op::Global, nullptr, nullptr, IT_W, gi), e->ty, TC_RO);
  }

  // --- expressions ---
  RIVR_NOINLINE Inst* arith(Tok op, Inst* a, Inst* b, Type* t) {
    if (t->isFloat())
      return farith(op, a, b);
    bool s = t->sign;
    switch (op) {
    case T_PLUS: return norm(bin(Op::Add, a, b), t);
    case T_MINUS: return norm(bin(Op::Sub, a, b), t);
    case T_STAR: return norm(bin(Op::Mul, a, b), t);
    case T_SLASH: return s ? norm(bin(Op::DivS, a, b), t) : bin(Op::DivU, a, b);
    case T_PERCENT: return bin(s ? Op::RemS : Op::RemU, a, b);
    case T_AMP: return bin(Op::And, a, b);
    case T_PIPE: {
      Inst* r = s ? nullptr : rotation(a, b, t);
      return r ? r : bin(Op::Or, a, b);
    }
    case T_CARET: return bin(Op::Xor, a, b);
    case T_SHL: return norm(bin(Op::Shl, a, b), t);
    case T_SHR: return bin(s ? Op::ShrA : Op::ShrL, a, b);
    case T_ROTL:
    case T_ROTR: return rot(op == T_ROTL ? Op::RotL : Op::RotR, a, b, t);
    default: fatal("internal: bad arithmetic operator");
    }
  }

  // rotate of the type's width, the count is taken modulo the width;
  // targets without it get shifts from the generic expansion
  RIVR_NOINLINE Inst* rot(Op op, Inst* a, Inst* b, Type* t) {
    u32 w = t->bits;
    b = toWord(b);
    Simplified s;
    if (simplifyBinary(op, a, b, M.wordBits, s, w))
      return norm(s.value ? s.value : icnst(s.k, a->ty), t);
    return norm(vnEmit(op, a, b, a->ty, w), t);
  }

  // whether evaluating e may leave a temporary with a destructor
  RIVR_NOINLINE bool makesTemp(Expr* e) const {
    if (!e)
      return false;
    bool block = e->k == EK::If || e->k == EK::Block || e->k == EK::Switch;
    if ((block || e->k == EK::Call || e->k == EK::Ctor) && e->ty && e->ty->plain()->kind == Type::Struct && e->ty->plain()->sd->dtor)
      return true;
    if (makesTemp(e->a) || ((e->k == EK::Binary || e->k == EK::Index) && makesTemp(e->b)) || (block && makesTempIn(e->st)))
      return true;
    for (Expr* a : e->args)
      if (makesTemp(a))
        return true;
    return false;
  }
  RIVR_NOINLINE bool makesTempIn(Stmt* s) const {
    if (!s)
      return false;
    bool found = makesTemp(s->e) || makesTemp(s->lhs);
    if (s->k == SK::If)
      found = found || makesTempIn(s->then_) || makesTempIn(s->else_);
    if (s->k == SK::Block)
      for (Stmt* b : s->body)
        found = found || makesTempIn(b);
    if (s->k == SK::Switch)
      for (const Case& c : s->cases)
        found = found || makesTempIn(c.body);
    return found;
  }

  // x << n | x >> -n of an unsigned type is a rotate, its counts are below the width
  RIVR_NOINLINE Inst* rotation(Inst* a, Inst* b, Type* t) {
    u32 w = t->bits;
    if (w < 32 || w > M.wordBits)
      return nullptr;
    auto shifted = [w](Inst* v) { return v->op == Op::ZExt && v->imm == w && v->args[0]->op == Op::Shl ? v->args[0] : v; };
    a = shifted(a), b = shifted(b);
    if (a->op != Op::Shl)
      std::swap(a, b);
    bool exact;
    if (a->op != Op::Shl || b->op != Op::ShrL || a->args[0] != b->args[0])
      return nullptr;
    i32 way = oppositeCounts(a->args[1], b->args[1], w, exact);
    return way ? rot(way > 0 ? Op::RotL : Op::RotR, a->args[0], (way > 0 ? a : b)->args[1], t) : nullptr;
  }

  // branches on condition e: && and || short-circuit into the targets
  // without a boolean value (plain: none leaves a temporary), ! swaps them
  RIVR_NOINLINE void branch(Expr* e, Block* t, Block* el, bool plain = false) {
    // what is expected of the whole and so of its parts
    auto part = [&](Expr* x, u8 h) {
      if (h && !x->expect)
        x->expect = h;
    };
    if (e->k == EK::Binary && e->op == (e->expect == 1 ? T_ANDAND : T_OROR)) {
      part(e->a, e->expect);
      part(e->b, e->expect);
    } else if (e->k == EK::Unary && e->op == T_BANG && e->expect) {
      part(e->a, 3 - e->expect);
    }
    if (e->k == EK::Binary && (e->op == T_ANDAND || e->op == T_OROR) && (plain || !makesTemp(e))) {
      Block* mid = newBlockAfter(cur);
      if (e->op == T_ANDAND)
        branch(e->a, mid, el, true);
      else
        branch(e->a, t, mid, true);
      seal(mid);
      cur = mid;
      branch(e->b, t, el, true);
      return;
    }
    if (e->k == EK::Unary && e->op == T_BANG) {
      branch(e->a, el, t, plain);
      return;
    }
    u32 tm = tempDtors.n;
    Inst* v = rval(e);
    runTempDtors(tm);
    condbr(v, t, el, e->expect);
  }

  RIVR_NOINLINE Inst* logic(Expr* e) {
    u32 tv = newTemp(IT_W);
    auto nested = [](Expr* x) { return x->k == EK::Binary && (x->op == T_ANDAND || x->op == T_OROR); };
    // several operands: one condition, 1 or 0 by where it ends
    if ((nested(e->a) || nested(e->b)) && !makesTemp(e)) {
      Block* e0 = cur;
      u32 d0 = defs;
      Inst *one = cnst(1), *zero = cnst(0);
      Block *t = newBlock(false), *el = newBlock(false), *join = newBlock(false);
      branch(e, t, el, true);
      for (Block* b : {t, el}) {
        seal(b);
        cur = b;
        writeVar(tv, cur, b == t ? one : zero);
        br(join);
      }
      region(e0, d0, join);
      seal(join);
      cur = join;
      return readVar(tv, join);
    }
    Inst* a = rval(e->a);
    writeVar(tv, cur, a);
    Block* pre = cur;
    Inst* zero = cnst(0);
    u32 d0 = defs;
    Block *rhs = newBlock(false), *join = newBlock(false);
    if (e->op == T_ANDAND)
      condbr(a, rhs, join);
    else
      condbr(a, join, rhs);
    seal(rhs);
    cur = rhs;
    u32 tm = tempDtors.n;
    Inst* b = rval(e->b);
    flagTemps(tm, pre, zero);
    writeVar(tv, cur, b);
    br(join);
    region(pre, d0, join);
    seal(join);
    cur = join;
    Inst* v = readVar(tv, join);
    protectTemps(tm);
    return v;
  }

  // only u64 needs the unsigned conversion, narrower ints are exact in i64
  RIVR_NOINLINE Inst* fcast(Inst* v, Type* from, Type* to) {
    if (from->isFloat() && to->isFloat()) {
      // the same type: a rounding where values may hold more
      if (from->bits == to->bits)
        return M.excess && from->bits >= 32 && from->bits <= 64 && !foldable(v) ? conv(Op::FConv, v, ity(to), true) : v;
      if ((from->bits == 16 && to->bits > 64) || (from->bits > 64 && to->bits == 16))
        return fcast(fcast(v, from, types.tf32), types.tf32, to);
      if (foldable(v) && to->bits <= 64)
        return fconst(fval(v), ity(to));
      return conv(Op::FConv, v, ity(to), true);
    }
    // f16 through f32 is exact (integers from 65520 on are infinite), where
    // the target has no f16 conversion or the integer is wider than a word
    bool half = (to->isFloat() && to->bits == 16) || (from->isFloat() && from->bits == 16);
    if (half && !isC(v) && (!(M.features & FT_F16) || ity(to->isFloat() ? from : to) != IT_W || from->bits > 64 || to->bits > 64))
      return fcast(fcast(v, from, types.tf32), types.tf32, to);
    if (to->isFloat()) {
      // unsigned conversion when the value fills its register
      bool uns = from->isInt() && !from->sign && from->bits >= M.wordBits;
      u64 uv = isC(v) ? (u64)extConst(v->imm, intBits(v->ty, M.wordBits), false) : 0;
      if (isC(v) && to->bits == 32) {
        float fl = uns ? (float)uv : (float)v->imm;
        u32 u;
        memcpy(&u, &fl, 4);
        return fcnst(u, IT_F32);
      }
      if (isC(v) && to->bits <= 64)
        return fconst(uns ? (double)uv : (double)v->imm, ity(to));
      return conv(Op::IToF, v, ity(to), !uns);
    }
    // out of range float to integer conversions are target specific
    bool uns = !to->sign && to->bits >= M.wordBits;
    u8 rty = ity(to);
    i64 r;
    if (foldable(v) && foldUnary(Op::FToI, rty, v->ty, v->imm, 0, !uns, M.wordBits, r))
      return norm(icnst(r, rty), to);
    // size 4: to at most 32 bits, vectors may convert to lanes of them
    bool narrow = to->bits < 32 || (to->bits == 32 && to->sign);
    return norm(vnEmit(Op::FToI, v, nullptr, rty, 0, narrow ? 4 : 0, !uns), to);
  }

  // in a constant expression a signed result that does not fit and a shift by
  // the width are errors, also of constants: left to the evaluation
  bool checks(const Type* t, bool shift = false) const { return owners && t->isInt() && t->bits <= 64 && (shift || (t->sign && !M.wrapv)); }
  Inst* checked(Op op, Inst* a, Inst* b, const Type* t) {
    Inst* r = emit(op, a, b);
    r->ty = a->ty;
    r->imm = t->bits;
    r->noOvf = true;
    return r;
  }

  RIVR_NOINLINE Inst* binary(Expr* e) {
    if (e->op == T_ANDAND || e->op == T_OROR)
      return logic(e);
    Type* t = e->a->ty;
    Inst* a = rval(e->a);
    Inst* b = rval(e->b);
    if (t->isFloat()) {
      switch (e->op) {
      case T_EQ: return fbin(Op::FEq, a, b);
      case T_NE: return fbin(Op::FNe, a, b);
      case T_LT: return fbin(Op::FLt, a, b);
      case T_LE: return fbin(Op::FLe, a, b);
      case T_GT: return fbin(Op::FLt, b, a);
      case T_GE: return fbin(Op::FLe, b, a);
      default: return farith(e->op, a, b);
      }
    }
    bool u = !(t->isInt() && t->sign);
    if ((e->op == T_EQ || e->op == T_NE) && (t->plain()->kind == Type::Ptr || t->plain()->kind == Type::Fn)) {
      Inst* c = bin(e->op == T_EQ ? Op::Eq : Op::Ne, a, b);
      c->ptr = c->op == Op::Eq || c->op == Op::Ne;
      return c;
    }
    switch (e->op) {
    case T_EQ: return bin(Op::Eq, a, b);
    case T_NE: return bin(Op::Ne, a, b);
    case T_LT: return bin(u ? Op::LtU : Op::LtS, a, b);
    case T_LE: return bin(u ? Op::LeU : Op::LeS, a, b);
    case T_GT: return bin(u ? Op::LtU : Op::LtS, b, a);
    case T_GE: return bin(u ? Op::LeU : Op::LeS, b, a);
    default: {
      bool sum = e->op == T_PLUS || e->op == T_MINUS || e->op == T_STAR;
      if (e->noOvf && checks(t) && (sum || e->op == T_SLASH || e->op == T_PERCENT))
        return checked(e->op == T_PLUS ? Op::Add : e->op == T_MINUS ? Op::Sub
                                               : e->op == T_STAR    ? Op::Mul
                                               : e->op == T_SLASH   ? Op::DivS
                                                                    : Op::RemS,
                       a, b, t);
      if ((e->op == T_SHL || e->op == T_SHR) && checks(t, true))
        return norm(checked(e->op == T_SHL ? Op::Shl : t->sign ? Op::ShrA
                                                               : Op::ShrL,
                            a, b, t),
                    t);
      u32 id = f->nextId;
      Inst* r = arith(e->op, a, b, t);
      // made here (an equal value from before may wrap) and of these operands
      if (sum && e->noOvf && !M.wrapv && t->isInt() && t->sign && r->op == Op::SExt && r->id >= id) {
        Inst* x = r->args[0];
        bool op = x->op == Op::Add || x->op == Op::Sub || x->op == Op::Mul || x->op == Op::Shl;
        r->noOvf = op && ((x->args[0] == a && (x->args[1] == b || isC(x->args[1]))) || (x->args[0] == b && (x->args[1] == a || isC(x->args[1]))));
      }
      // the shift made here; a value from before is either's
      if (e->op == T_SHL || e->op == T_SHR)
        if (Inst* d = r->op == Op::SExt || r->op == Op::ZExt ? r->args[0] : r; (d->op == Op::Shl || d->op == Op::ShrL || d->op == Op::ShrA) && d->args[0] == a && d->args[1] == b)
          d->noOvf = e->noOvf && t->size() <= 4 && (d->noOvf || d->id >= id);
      // only this division: a simplification may give another value
      if (e->exact && (r->op == Op::DivS || r->op == Op::DivU) && r->args[0] == a && r->args[1] == b)
        r->ptr = true;
      if (e->noOvf && !sum && t->size() <= 4)
        if (Inst* d = r->op == Op::DivS || r->op == Op::RemS ? r : r->args.n ? r->args[0]
                                                                             : nullptr;
            d && (d->op == Op::DivS || d->op == Op::RemS) && d->args[0] == a && d->args[1] == b)
          d->noOvf = true;
      return r;
    }
    }
  }

  // Apple's arm64 packs the arguments beyond the registers, each aligned to its
  // size (ARM64 Function Calling Conventions): those of an imported function's
  // call from callBuf[base] on, in words of the class whose registers are used up
  RIVR_NOINLINE void packStackArgs(Expr* e, u32 base) {
    const u32 regs = 8;
    u32 n[2] = {}, kept = base, at = 0;  // integers, floats
    Vec<Inst*> words;
    for (u32 k = 1; k < e->args.n; k++) {
      Inst* a = callBuf[base + k - 1];
      if (n[isFloatTy(a->ty)]++ < regs) {
        callBuf[kept++] = a;
        continue;
      }
      u32 size = e->args[k]->ty->plain()->size();
      if (isFloatTy(a->ty))
        a = conv(Op::Bitcast, a, IT_W, false);
      a = normBits(a, size * 8, false);
      at = alignUp(at, size);
      if (at % 8)
        words.back() = bin(Op::Or, words.back(), bin(Op::Shl, a, cnst(at % 8 * 8)));
      else
        words.push(a);
      at += size;
    }
    callBuf.resize(kept);
    for (Inst* w : words)
      callBuf.push(n[0] >= regs ? w : conv(Op::Bitcast, w, IT_F64, false));
  }

  // a call's value; for an aggregate result the address of a copy
  // pieces: several results in registers are given there, not in a slot
  RIVR_NOINLINE Inst* call(Expr* e, Vec<Inst*>* pieces = nullptr, Inst* sretDst = nullptr) {
    if (e->builtin && e->builtin != BI_SYSCALL)
      return builtin(e);
    if (e->builtin) {
      // a system call named by a string calls that imported function
      // (IRModule::imports, its index in imm)
      bool imp = e->args[0]->k == EK::Str;
      if (imp && !M.libCalls)
        errorAt(e->loc, "system calls by name need a target that imports them");
      if (imp && !strchr(S(e->args[0]->sym), '!'))
        errorAt(e->loc, "an imported function is named \"dll!function\"");
      // system call arguments are words, an imported function's also floats
      u32 base = callBuf.n;
      for (u32 k = imp; k < e->args.n; k++) {
        Inst* a = rval(e->args[k]);
        callBuf.push(a->ty == IT_F32 || a->ty == IT_F64 ? a : toWord(a));
      }
      if (imp && M.macho && M.cc == CC_AAPCS64)
        packStackArgs(e, base);
      // freestanding: a call of the runtime's function of word parameters,
      // missing arguments 0 (before the call that reads them)
      Func* g = imp ? nullptr : sysFn(e->loc);
      if (g) {
        while (callBuf.n - base < g->params.n)
          callBuf.push(cnst(0));
        callBuf.resize(base + g->params.n);
      }
      Inst* c = emit(g ? Op::Call : Op::Syscall);
      if (imp) {
        Sym s = e->args[0]->sym;
        if (s >= M.importOf.n)
          M.importOf.resize(s + 1);
        if (!M.importOf[s]) {
          M.imports.push(s);
          M.importOf[s] = M.imports.n;
        }
        c->imm = M.importOf[s] - 1;
        c->ptr = true;
      } else if (g)
        c->imm = g->index;
      for (u32 k = base; k < callBuf.n; k++)
        addArg(c, callBuf[k]);
      callBuf.resize(base);
      memSync();
      mem.clear();
      return isWideTy(ity(e->ty)) ? conv(Op::Ext64, c, ity(e->ty), true) : c;
    }
    if (e->fn && !e->fn->body)
      if (Inst* r = libCall(e))
        return r;
    // direct, or through a function value (its target first)
    Type* ft = e->fn ? e->fn->ty : e->a->ty->plain();
    u32 si = e->fn ? 0 : sigOfType(ft);
    AbiSig& s = e->fn ? sigOf(e->fn) : *typeSigs[si];
    // the frame, and so the arguments at its end, aligned as for a slot
    if (s.stackAlign > M.stackAlign)
      addSlot(0, s.stackAlign);
    Type* ret = ft->elem;
    u32 base = callBuf.n;
    if (!e->fn)
      callBuf.push(rval(e->a));
    Inst* res = nullptr;
    if (s.sret) {
      res = sretDst ? sretDst : slotAt(newSlot(ret));
      callBuf.push(res);
    }
    u32 tm = tempDtors.n;
    for (u32 k = 0; k < e->args.n; k++)
      argPieces(e->args[k], ft->params[k], s.params[k], callBuf);
    dropArgs(tm);
    // (a call with '...' goes through the address)
    const Expr* callee = e->fn ? e : e->a;
    while (callee->k == EK::Cast)
      callee = callee->a;
    f->returnsTwice |= callee->fn && callee->fn->returnsTwice;
    Inst* c = emit(e->fn ? Op::Call : Op::CallInd);
    for (u32 k = base; k < callBuf.n; k++)
      addArg(c, callBuf[k]);
    callBuf.resize(base);
    c->imm = e->fn ? idOf(e->fn) : si;
    // the callee may read and write any slot whose address escaped
    memSync();
    mem.clear();
    if (!aggregate(ret)) {
      c->ty = half(ret) ? (u8)IT_W : ity(ret);
      if (isFloatTy(c->ty) && !isFloatTy(s.ret.pieces[0].ty)) {
        const u8 ty = c->ty;
        c->ty = s.ret.pieces[0].ty;
        return bits(c, ty, s.ret.pieces[0].size);
      }
      // rivr callees return narrow results normalized (except RV64 u32 and
      // above retBits); external/indirect callees (e.g. libc) and another
      // compiler's copy of a weak one may leave upper bits undefined
      bool own = e->fn && e->fn->body && !e->fn->weak && !(M.interpose && e->fn->pub);
      // extended as an argument
      if (c->ty == IT_W && ret->bits <= 32 && ret->isInt() && (own ? !s.retBits : M.abiExt != ABI_EXT_NONE)) {
        c->sign = ret->sign || rvU32(ret);
        c->size = (u8)(ret->bits / 8);
      }
      if (s.retBits && own)
        return ext(ret->sign && ret->isInt() ? Op::SExt : Op::ZExt, c, s.retBits);
      bool extRet = !own && (ret->isInt() || ret->kind == Type::Bool) && ret->bits < M.wordBits;
      return rvU32(ret) || half(ret) || extRet ? fromAbi(c, ret) : c;
    }
    if (s.sret) {
      c->ty = s.retPtr ? (u8)IT_W : (u8)IT_VOID;
      return halves(ret) ? load(res, ret, typeClass(ret)) : res;
    }
    // the result pieces, the first the call's value, into a copy
    const Vec<AbiPiece>& ps = s.ret.pieces;
    c->ty = ps.n ? ps[0].ty : (u8)IT_VOID;
    Vec<Inst*> rs;
    rs.push(c);
    for (u32 k = 1; k < ps.n; k++) {
      Inst* r = emit(Op::CallRes, c);
      r->imm = k;
      r->ty = ps[k].ty;
      rs.push(r);
    }
    // one piece per result, normalized like rivr's values
    if (pieces && ret->sd->multi) {
      for (u32 k = 0; k < rs.n; k++) {
        Type* ft = ret->sd->fields[k].ty;
        pieces->push(rvU32(ft) || half(ft) ? fromAbi(rs[k], ft) : rs[k]);
      }
      return nullptr;
    }
    // (the last register may be wider or more aligned than the object, which a slot has room for)
    bool direct = sretDst && !halves(ret);
    for (const AbiPiece& p : ps) {
      u32 sz = p.ty == IT_W && (!p.size || p.size > M.wordBits / 8) ? M.wordBits / 8 : p.size;
      direct &= p.off + sz <= ret->size() && ret->align() >= sz && !(p.off & (sz - 1));
    }
    res = direct ? sretDst : slotAt(newSlot(ret));
    for (u32 k = 0; k < ps.n; k++)
      storePiece(res, rs[k], ps[k]);
    if (sretDst && !direct)
      copyMem(sretDst, res, ret, ret);
    return halves(ret) ? load(res, ret, typeClass(ret)) : res;
  }

  // an index as a word: C's sums and products of ints do not overflow, so in
  // words they are exact without their extension
  RIVR_NOINLINE Inst* exact(Inst* v) {
    if (v->op != Op::SExt || !v->noOvf)
      return v;
    Inst* x = v->args[0];
    Inst *a = exact(x->args[0]), *b = exact(x->args[1]);
    return a == x->args[0] && b == x->args[1] ? x : bin(x->op, a, b);
  }

  RIVR_NOINLINE Inst* cast(Expr* e) {
    Type *from = e->a->ty, *to = e->ty;
    Inst* v = rval(e->a);
    if (from->isFloat() || to->isFloat())
      return fcast(v, from, to);
    // integers wider than the word: between the IR integer types
    u8 ft = v->ty, tt = ity(to);
    u32 fb = intBits(ft, M.wordBits), tb = intBits(tt, M.wordBits);
    if (fb > tb) {
      v = isC(v) ? icnst(v->imm, tt) : conv(Op::Trunc64, v, tt, false);
      return to->isInt() ? norm(v, to) : v;
    }
    if (tb > fb) {
      bool s = from->isInt() && from->sign;
      if (isC(v))
        return icnst(s ? v->imm : extConst(v->imm, fb, false), tt);
      return conv(Op::Ext64, v, tt, s);
    }
    if ((to->isInt() || isAddr(to)) && (from->isInt() || from->kind == Type::Bool || isAddr(from))) {
      u32 fb = from->isInt() ? from->bits : isAddr(from) ? M.ptrBits
                                                         : 1;
      u32 tb = to->isInt() ? to->bits : M.ptrBits;
      bool fs = from->isInt() ? from->sign : isAddr(from) && M.ptrSigned;
      bool ts = to->isInt() ? to->sign : M.ptrSigned;
      bool widen = tb > fb && (!fs || ts);
      bool same = tb == fb && ts == fs;
      if (!widen && !same)
        v = norm(v, to);
    }
    return v;
  }

  // struct copy in chunks of its alignment (words where the target loads them
  // at any address), at most a word; volatile parts make all accesses so
  RIVR_NOINLINE void copyMem(Inst* dst, Inst* src, Type* t, Type* from, bool dstUnion = false, bool srcUnion = false) {
    bool dv = t->anyVol(), sv = from->anyVol();
    // the evaluation of constants copies classes whole: no pieces that split an address
    if (!dv && !sv && (hooks || (t->size() > 64 && wantMemOp(M, Op::MemCopy, (i64)t->size())))) {
      memSync();
      mem.clear();
      Inst* n = cnst((i64)t->size());
      Inst* m = emit(Op::MemCopy, dst, src);
      addArg(m, n);
      m->ty = IT_VOID;
      return;
    }
    if (Type* v = t->plain(); !dv && !sv && M.vec.casts && v->kind == Type::Struct && v->sd->lanes && (v->size() >= 16 || (v->size() == 8 && M.vec.halves)) && v->size() <= M.vec.maxBytes() &&
                              (v->size() == 8 || (t->align() >= M.vec.align && from->align() >= M.vec.align))) {
      vecAccess(dst, v, vecAccess(src, v));
      mem.clear();
      return;
    }
    u32 al = t->align() < from->align() ? t->align() : from->align();
    u32 chunk = al < M.accessAlign(M.wordBits / 8) && (dv || sv || !(M.features & FT_MISALIGNED)) ? al : M.wordBits / 8;
    auto chunkType = [&](u32 n) {
      Type* ct = n == 1 ? types.tu8 : n == 2 ? types.tu16
                                  : n == 4   ? types.tu32
                                             : types.tu64;
      return types.qual(ct, sv, false, false, al < ct->align() ? al : 0);
    };
    u64 off = 0;
    // a long one by a counted loop, for the vectorizer or as a call
    if (t->size() > 32 * (M.wordBits / 8)) {
      mem.clear();
      Type* ct = chunkType(chunk);
      u32 iv = newTemp(IT_W);
      writeVar(iv, cur, cnst(0));
      Block *body = newBlock(false), *exit = newBlock(false);
      br(body);
      cur = body;
      Inst* i = readVar(iv, body);
      Inst* o = bin(Op::Shl, i, cnst(__builtin_ctz(chunk)));
      Inst* v = load(bin(Op::Add, src, o), ct, (u8)TC_ANY);
      store(bin(Op::Add, dst, o), v, chunk, dv, (u8)TC_ANY, al < ct->plain()->align());
      Inst* next = bin(Op::Add, i, cnst(1));
      writeVar(iv, cur, next);
      condbr(emit(Op::LtU, next, cnst((i64)(t->size() / chunk))), body, exit);
      seal(body);
      seal(exit);
      cur = exit;
      off = t->size() / chunk * chunk;
    }
    // a group's loads before its stores: the straight-line vectorizer joins them
    struct Piece {
      Inst* v;
      u64 off;
      u32 size;
      u8 tc;
      bool mis;
    } part[4];
    while (off < t->size()) {
      u32 n = 0;
      for (; n < countof(part) && off < t->size(); off += chunk) {
        while (off + chunk > t->size())
          chunk /= 2;
        Type* ct = chunkType(chunk);
        u8 tc = classAt(t, off, chunk);
        Inst* v = load(off ? bin(Op::Add, src, cnst((i64)off)) : src, ct, srcUnion ? (u8)TC_ANY : tc);
        part[n++] = Piece{v, off, chunk, dstUnion ? (u8)TC_ANY : tc, al < ct->plain()->align()};
      }
      for (u32 k = 0; k < n; k++) {
        const Piece& x = part[k];
        store(x.off ? bin(Op::Add, dst, cnst((i64)x.off)) : dst, x.v, x.size, dv, x.tc, x.mis);
      }
    }
  }
  // the TypeClass of the scalar field of t at exactly bytes [off, off + n),
  // TC_ANY for parts of several fields, padding and unions
  RIVR_NOINLINE static u8 classAt(Type* t, u64 off, u32 n) {
    if (t->kind == Type::Array) {
      u64 es = t->elem->size();
      return es ? classAt(t->elem, off % es, n) : (u8)TC_ANY;
    }
    if (t->kind == Type::Struct) {
      if (t->sd->isUnion)
        return TC_ANY;
      for (const Field& fl : t->sd->fields)
        if (fl.off <= off && off + n <= fl.off + fl.ty->size())
          return classAt(fl.ty, off - fl.off, n);
      return TC_ANY;
    }
    return off == 0 && t->size() == n ? typeClass(t) : (u8)TC_ANY;
  }

  // zero dst (aligned to al) and invoke constructor e->fn on it
  RIVR_NOINLINE void constructAt(Inst* dst, Expr* e, u32 al) {
    Func* cf = e->fn;
    Type* ft = cf->ty;
    AbiSig& s = sigOf(cf);
    u32 base = callBuf.n, tm = tempDtors.n;
    callBuf.push(dst);
    for (u32 k = 0; k < e->args.n; k++)
      argPieces(e->args[k], ft->params[k + 1], s.params[k + 1], callBuf);
    dropArgs(tm);
    zeroRange(dst, 0, e->ty->size(), al, e->ty->anyVol());
    Inst* c = emit(Op::Call);
    for (u32 k = base; k < callBuf.n; k++)
      addArg(c, callBuf[k]);
    callBuf.resize(base);
    c->imm = cf->index;
    c->ty = IT_VOID;
    memSync();
    mem.clear();
  }

  // the object with a destructor that is a block's value, in place: one of
  // the block's own is a temporary of the full expression
  RIVR_NOINLINE Inst* blockTemp(Stmt* b) {
    u32 vmark = scopedVars.n, mark = defers.n, ehMark = ehScopes.n, tm = tempDtors.n, n = b->body.n - 1;
    Expr* v = b->body[n]->e;
    bool own = false;
    TempEnd saved = tempEnd;
    tempEnd = b->full ? OWN : JOINED;
    for (u32 k = 0; k < n; k++) {
      own |= v->k == EK::Name && b->body[k]->k == SK::Let && b->body[k]->var == v->var;
      stmt(b->body[k]);
    }
    Inst* a = addr(v);
    tempEnd = saved;
    if (own) {
      Vec<Stmt*> all;
      for (u32 k = mark; k < defers.n; k++)
        all.push(defers[k]);
      cutDefers(mark);
      for (Stmt* d : all)
        if (!d || d->var != v->var)
          defers.push(d);
    }
    leaveBlock(tm, mark, ehMark, vmark);
    if (own)
      pushTempDtor(v->ty->plain()->sd->dtor, a);
    return a;
  }

  // a call through the address would not know the convention
  void addressed(const Expr* e) {
    if (e->fn->regparm)
      errorAt(e->loc, "the address of the 'regparm' function '%s' is not supported yet", S(e->fn->name));
  }
  Inst* fnAddr(const Expr* e) {
    addressed(e);
    return vnEmit(Op::Func, nullptr, nullptr, IT_W, idOf(e->fn));
  }

  RIVR_NOINLINE Inst* addr(Expr* e) {
    switch (e->k) {
    case EK::Name: return e->fn ? fnAddr(e) : slotAddr(e->var);
    case EK::Call: {
      Inst* a = call(e);
      if (e->ty && e->ty->plain()->kind == Type::Struct && e->ty->plain()->sd->dtor)
        pushTempDtor(e->ty->plain()->sd->dtor, a);
      return a;
    }
    case EK::Deref: return rval(e->a);
    // through a pointer, or within a struct in memory
    case EK::Field: {
      Inst* base = e->a->ty->kind == Type::Ptr ? rval(e->a) : addr(e->a);
      return !e->ival ? base : M.ptrBits < M.wordBits ? pointer(base, cnst((i64)e->ival), !M.wrapv)
                                                      : bin(Op::Add, base, cnst((i64)e->ival));
    }
    case EK::Index: {
      bool arr = e->a->ty->kind == Type::Array;
      Inst* base = arr ? addr(e->a) : rval(e->a);
      Inst* idx = rval(e->b);
      idx = exact(toWord(idx));
      Inst* sz = cnst((i64)e->ty->size());
      Inst* off = bin(Op::Mul, idx, sz);
      u32 bound = arr && !isC(off) && e->a->ty->len > 1 && e->a->ty->size() <= UINT32_MAX ? (u32)e->a->ty->size() : 0;
      // an unsigned index of the pointer's width or more may stand for a negative one
      Type* it = e->b->ty;
      return pointer(base, off, !M.wrapv && (!it->isInt() || it->sign || it->bits < M.ptrBits), bound);
    }
    // a literal in a temporary
    case EK::ArrayLit:
    case EK::StructLit: {
      u32 sl = newSlot(e->ty);
      Inst* a = slotAt(sl);
      storeLit(a, e, e->ty, f->slots[sl].align);
      return a;
    }
    case EK::Ctor: {
      u32 sl = newSlot(e->ty);
      Inst* a = slotAt(sl);
      constructAt(a, e, f->slots[sl].align);
      if (e->ty->sd->dtor)
        pushTempDtor(e->ty->sd->dtor, a);
      return a;
    }
    case EK::If:
    case EK::Block:
    case EK::Switch: {
      if (fn->cxx && e->k == EK::Block && e->ty->plain()->kind == Type::Struct && e->ty->plain()->sd->dtor && e->st->body.n &&
          e->st->body[e->st->body.n - 1]->k == SK::Expr)
        return blockTemp(e->st);
      u32 sl = newSlot(e->ty);
      Inst* a = slotAt(sl);
      valueIn(e, a, e->ty, f->slots[sl].align);
      if (e->ty && e->ty->plain()->kind == Type::Struct && e->ty->plain()->sd->dtor)
        pushTempDtor(e->ty->plain()->sd->dtor, a);
      return a;
    }
    case EK::Cast:
      if (e->a && e->ty && e->ty->plain()->kind == Type::Struct)
        return addr(e->a);
      fatal("internal: expression is not addressable");
    default: fatal("internal: expression is not addressable");
    }
  }

  RIVR_NOINLINE Inst* rval(Expr* e) {
    switch (e->k) {
    case EK::Int: return icnst(e->neg ? (i64)(0 - e->ival) : (i64)e->ival, ity(e->ty));
    case EK::Float: return e->ty->bits > 64 ? extendedConst(e) : fcnst(e->ival, ity(e->ty));
    case EK::Bool: return cnst((i64)e->ival);
    case EK::Null: return cnst(0);
    case EK::Str: return vnEmit(Op::Global, nullptr, nullptr, IT_W, strIndex(e->sym));
    case EK::Addr: {
      Inst* g = e->fn ? fnAddr(e) : e->var ? slotAddr(e->var)
                                           : vnEmit(Op::Global, nullptr, nullptr, IT_W, strIndex(e->sym));
      return e->ival ? bin(Op::Add, g, cnst((i64)e->ival)) : g;
    }
    case EK::Name:
      if (e->fn)
        return fnAddr(e);
      if (e->var->value)
        return rval(e->var->value);
      if (e->var->mem)
        return load(slotAddr(e->var), e->ty, typeClass(e->ty));
      return readVar(e->var->id, cur);
    case EK::Unary: {
      Inst* a = rval(e->a);
      if (e->op == T_BANG)
        return bin(Op::Xor, a, cnst(1));
      if (e->ty->isFloat())
        return fneg(a);
      if (e->op == T_MINUS && checks(e->ty))
        return checked(Op::Sub, icnst(0, a->ty), a, e->ty);
      return norm(un(e->op == T_MINUS ? Op::Neg : Op::Not, a), e->ty);
    }
    case EK::Binary: return binary(e);
    case EK::Call: {
      Inst* a = call(e);
      if (e->ty && e->ty->plain()->kind == Type::Struct && e->ty->plain()->sd->dtor)
        pushTempDtor(e->ty->plain()->sd->dtor, a);
      return a;
    }
    case EK::Index:
    case EK::Deref:
    case EK::Field: return load(addr(e), e->ty, e->ro ? (u8)TC_RO : lvClass(e));
    case EK::AddrOf: return addr(e->a);
    case EK::Cast: return cast(e);
    case EK::Block:
    case EK::If:
    case EK::Switch: return e->ty->kind == Type::Struct ? addr(e) : valueIn(e);
    case EK::Ctor: return addr(e);
    // literals are stored into memory, storeLit
    case EK::ArrayLit:
    case EK::StructLit:
    case EK::SizeOf:
    case EK::Move: fatal("internal: undesugared expression as a value");
    }
    return nullptr;
  }

  // value of a valued Block, If, Switch or tail Expr, or store its struct
  // result into dst (aligned to dstAl); null if it diverges or stores
  RIVR_NOINLINE Inst* evalStmt(Stmt* s, Inst* dst = nullptr, Type* dstTy = nullptr, u32 dstAl = 0) {
    switch (s->k) {
    case SK::Expr: {
      curLoc = s->loc;
      u32 tm = tempDtors.n;
      Inst* v = nullptr;
      if (dst)
        storeStruct(dst, s->e, dstTy, dstAl);
      else
        v = rval(s->e);
      if (tempEnd == OWN)
        runTempDtors(tm);
      return v;
    }
    case SK::Block: {
      Inst* v = nullptr;
      u32 vmark = scopedVars.n, mark = defers.n, ehMark = ehScopes.n, tm = tempDtors.n;
      for (u32 k = 0; k < s->body.n; k++)
        if (k + 1 == s->body.n && s->tail && (!dst || s->body[k]->ty))
          v = evalStmt(s->body[k], dst, dstTy, dstAl);
        else
          stmt(s->body[k]);
      leaveBlock(tm, mark, ehMark, vmark);
      return v;
    }
    case SK::If: {
      // the branch values meet in a temporary, like those of && and ||
      curLoc = s->loc;
      u32 tv = dst ? 0 : newTemp(ity(s->ty));
      Block* e0 = cur;
      u32 d0 = defs;
      // (the temporaries of a ?:'s condition live on, their landing pads cover the arms)
      Inst* c = fn->cxx && makesTemp(s->e) ? rval(s->e) : nullptr;
      Block *th = newBlock(false), *el = newBlock(false), *join = newBlock(false);
      Block* pre = cur;
      Inst* zero = cnst(0);
      u32 made = tempDtors.n;
      if (c)
        condbr(c, th, el);
      else
        branch(s->e, th, el);
      seal(th);
      seal(el);
      for (int k = 0; k < 2; k++) {
        cur = k ? el : th;
        Stmt* arm = k ? s->else_ : s->then_;
        u32 tm = tempDtors.n;
        if (dst && !arm->ty) {
          stmt(arm);
          runTempDtors(tm);
          continue;
        }
        if (Inst* v = evalStmt(arm, dst, dstTy, dstAl))
          writeVar(tv, cur, v);
        flagTemps(tm, pre, zero);
        br(join);
      }
      region(e0, d0, join);
      seal(join);
      cur = join;
      Inst* v = dst ? nullptr : readVar(tv, join);
      protectTemps(made);
      return v;
    }
    case SK::Switch: return switchStmt(s, true, dst, dstTy, dstAl);
    default: fatal("internal: statement has no value");
    }
  }
  // the value of an expression's Block, If or Switch
  Inst* valueIn(Expr* e, Inst* dst = nullptr, Type* dstTy = nullptr, u32 dstAl = 0) {
    TempEnd saved = tempEnd;
    tempEnd = TAIL;
    // (a GNU statement expression ends those of its last statement too)
    if (e->k == EK::Block && (!e->st->full || fn->cxx))
      tempEnd = e->st->full ? OWN : JOINED;
    Inst* v = evalStmt(e->st, dst, dstTy, dstAl);
    tempEnd = saved;
    return v;
  }
  Inst* valueOf(Stmt* s) { return evalStmt(s); }
  void storeStmt(Inst* dst, Stmt* s, Type* t, u32 al) { evalStmt(s, dst, t, al); }

  // store a struct expression into an unaliased destination at dst (aligned to al)
  RIVR_NOINLINE void storeStruct(Inst* dst, Expr* e, Type* t, u32 al, bool dstUnion = false) {
    if (e->k == EK::StructLit || e->k == EK::ArrayLit)
      storeLit(dst, e, t, al, dstUnion);
    else if (e->k == EK::Ctor)
      constructAt(dst, e, al);
    else if (e->k == EK::Call) {
      Type* ft = e->fn ? e->fn->ty : e->a->ty->plain();
      bool isSret = (e->fn ? sigOf(e->fn) : *typeSigs[sigOfType(ft)]).sret;
      if ((isSret || !halves(e->ty)) && e->ty->plain() == t->plain() && !dstUnion)
        call(e, nullptr, dst);
      else
        copyMem(dst, call(e), t, e->ty, dstUnion, false);
    } else if (e->k == EK::Block || e->k == EK::If || e->k == EK::Switch)
      valueIn(e, dst, t, al);
    else
      copyMem(dst, addr(e), t, e->ty, dstUnion, inUnion(e));
  }

  // --- statements ---
  void deadBlock() { cur = newBlock(true); }

  // a Switch terminator of cur on word v; an integer wider than the word
  // switches on its high half, then on the low half
  typedef Pair<i64, Block*> CaseTo;
  RIVR_NOINLINE void switchTo(Inst* v, Vec<CaseTo>& cs, Block* def) {
    if (!cs.n) {
      br(def);
      return;
    }
    if (isWideTy(v->ty)) {
      u32 n = intBits(v->ty, M.wordBits), hb = n / 2;
      u8 ht = hb > M.wordBits ? (u8)IT_I32 : (u8)IT_W;
      Inst* lo = conv(Op::Trunc64, v, ht, false);
      Inst* hi = conv(Op::Trunc64, bin(Op::ShrL, v, cnst(hb)), ht, false);
      auto high = [&](i64 c) { return (u64)extConst(c, n, false) >> hb; };
      msort(cs, [&](const CaseTo& a, const CaseTo& b) { return high(a.first) < high(b.first); });
      Block* from = cur;
      Vec<CaseTo> outer, inner;
      for (u32 k = 0; k < cs.n;) {
        u64 h = high(cs[k].first);
        inner.clear();
        for (; k < cs.n && high(cs[k].first) == h; k++)
          inner.push(CaseTo{canonTy(cs[k].first, ht, M.wordBits), cs[k].second});
        Block* b = newBlock(true);
        outer.push(CaseTo{canonTy((i64)h, ht, M.wordBits), b});
        cur = b;
        switchTo(lo, inner, def);
      }
      cur = from;
      switchTo(hi, outer, def);
      return;
    }
    Vec<Inst*> ks;
    for (CaseTo& c : cs)
      ks.push(cnst(c.first));
    Inst* sw = emit(Op::Switch, v);
    sw->ty = IT_VOID;
    edge(cur, def);
    for (u32 k = 0; k < cs.n; k++) {
      addArg(sw, ks[k]);
      edge(cur, cs[k].second);
    }
  }
  RIVR_NOINLINE void cmpStrBytes(Inst* ptr, const char* lit, u32 off, u32 len, bool nul, Block* hit, Block* miss) {
    u32 end = len + (nul ? 1 : 0);
    if (off >= end) {
      br(hit);
      return;
    }
    u32 maxW = !nul && (M.features & FT_MISALIGNED) ? M.wordBits / 8 : 1;
    for (u32 j = off; j < end;) {
      u32 w = maxW;
      while (w > end - j)
        w >>= 1;
      u64 want = 0;
      for (u32 k = 0; k < w; k++)
        want |= (u64)(j + k < len ? (u8)lit[j + k] : 0u) << (8 * (M.bigEndian ? w - 1 - k : k));
      Inst* p = j ? bin(Op::Add, ptr, cnst((i64)j)) : ptr;
      Type* ct = w == 1 ? types.tu8 : w == 2 ? types.tu16
                                  : w == 4   ? types.tu32
                                             : types.tu64;
      if (w > 1)
        ct = types.qual(ct, false, false, false, 1);
      Inst* b = load(p, ct, 0);
      Inst* ok = bin(Op::Eq, b, cnst((i64)want));
      j += w;
      if (j == end)
        condbr(ok, hit, miss);
      else {
        Block* nxt = newBlock(false);
        condbr(ok, nxt, miss);
        seal(nxt);
        cur = nxt;
      }
    }
  }
  RIVR_NOINLINE Inst* switchStmt(Stmt* s, bool val = false, Inst* dst = nullptr, Type* dstTy = nullptr, u32 dstAl = 0) {
    Type* st = s->e->ty->plain();
    Block* e0 = cur;
    u32 d0 = defs;
    Block *join = newBlock(false), *def = join;
    Vec<Block*> bodies;
    bool hasDef = false;
    for (Case& c : s->cases) {
      Block* b = newBlock(false);
      bodies.push(b);
      if (!c.labels.n) {
        def = b;
        hasDef = true;
      }
    }
    u32 skipIdx = UINT32_MAX;
    if ((val || s->exhaustive) && !hasDef && bodies.n) {
      def = bodies.back();
      skipIdx = bodies.n - 1;
    }
    Vec<TempDtor> swTemps;
    Block *swDef = nullptr, *pre;
    Inst* zero;
    if (isStrPtr(st) || isStrStruct(st)) {
      bool isSlice = isStrStruct(st);
      Inst *ptr = nullptr, *len = nullptr;
      u32 tm = tempDtors.n;
      if (isSlice) {
        Inst* sa = addr(s->e);
        Field &fp = st->sd->fields[0], &fn = st->sd->fields[1];
        ptr = load(fp.off ? bin(Op::Add, sa, cnst((i64)fp.off)) : sa, fp.ty, typeClass(fp.ty));
        len = load(fn.off ? bin(Op::Add, sa, cnst((i64)fn.off)) : sa, fn.ty, typeClass(fn.ty));
      } else
        ptr = rval(s->e);
      while (tempDtors.n > tm) {
        popTempEhScope(tempDtors.back());
        swTemps.push(tempDtors.back());
        tempDtors.pop();
      }
      pre = cur;
      zero = cnst(0);
      if (swTemps.n && def == join) {
        swDef = newBlock(false);
        def = swDef;
      }
      struct StrEnt {
        Sym sym;
        Block* tgt;
        u32 key;
      };
      Vec<StrEnt> ents;
      for (u32 k = 0; k < s->cases.n; k++) {
        if (k == skipIdx)
          continue;
        for (Expr* l : s->cases[k].labels) {
          u32 slen = strtab.len(l->sym);
          u32 key = isSlice ? slen : (slen ? (u8)S(l->sym)[0] : 0u);
          ents.push(StrEnt{l->sym, bodies[k], key});
        }
      }
      if (!ents.n) {
        br(def);
      } else {
        msort(ents, [](const StrEnt& a, const StrEnt& b) { return a.key < b.key; });
        Inst* disc = isSlice ? len : load(ptr, types.tu8, 0);
        Vec<CaseTo> outer;
        Block* from = cur;
        for (u32 k = 0; k < ents.n;) {
          u32 key = ents[k].key, start = k;
          while (k < ents.n && ents[k].key == key)
            k++;
          Block* b = newBlock(false);
          outer.push(CaseTo{(i64)key, b});
          cur = b;
          for (u32 m = start; m < k; m++) {
            Block* miss = m + 1 < k ? newBlock(false) : def;
            u32 slen = strtab.len(ents[m].sym);
            cmpStrBytes(ptr, S(ents[m].sym), isSlice ? 0 : 1, slen, !isSlice, ents[m].tgt, miss);
            if (m + 1 < k) {
              seal(miss);
              cur = miss;
            }
          }
        }
        cur = from;
        switchTo(disc, outer, def);
        for (CaseTo& c : outer)
          seal(c.second);
      }
    } else {
      u32 tm = tempDtors.n;
      Inst* v = rval(s->e);
      runTempDtors(tm);
      pre = cur;
      zero = cnst(0);
      Vec<CaseTo> cs;
      struct RangeTo {
        i64 lo, hi;
        Block* tgt;
      };
      Vec<RangeTo> ranges;
      for (u32 k = 0; k < s->cases.n; k++) {
        if (k == skipIdx)
          continue;
        for (Expr* l : s->cases[k].labels) {
          if (l->k == EK::Binary && l->op == T_DOTDOT) {
            i64 lo = rval(l->a)->imm, hi = rval(l->b)->imm;
            u64 span = (u64)hi - (u64)lo;
            if (span <= 8)
              for (u64 d = 0; d <= span; d++)
                cs.push(CaseTo{(i64)((u64)lo + d), bodies[k]});
            else
              ranges.push(RangeTo{lo, hi, bodies[k]});
          } else
            cs.push(CaseTo{rval(l)->imm, bodies[k]});
        }
      }
      if (!ranges.n) {
        switchTo(v, cs, def);
      } else {
        if (cs.n) {
          Block* rb = newBlock(false);
          switchTo(v, cs, rb);
          seal(rb);
          cur = rb;
        }
        for (u32 k = 0; k < ranges.n; k++) {
          RangeTo& r = ranges[k];
          Inst* d = bin(Op::Sub, v, icnst(r.lo, v->ty));
          Inst* ok = bin(Op::LeU, d, icnst((i64)((u64)r.hi - (u64)r.lo), v->ty));
          Block* nxt = k + 1 < ranges.n ? newBlock(false) : def;
          condbr(ok, r.tgt, nxt);
          if (k + 1 < ranges.n) {
            seal(nxt);
            cur = nxt;
          }
        }
      }
    }
    u32 tv = val && !dst && s->ty ? newTemp(ity(s->ty)) : 0;
    for (u32 k = 0; k < bodies.n; k++) {
      seal(bodies[k]);
      cur = bodies[k];
      for (const TempDtor& td : swTemps)
        emitDtor(td);
      u32 tm = tempDtors.n;
      if (dst) {
        if (s->cases[k].body->ty) {
          storeStmt(dst, s->cases[k].body, dstTy, dstAl);
          flagTemps(tm, pre, zero);
          br(join);
        } else {
          stmt(s->cases[k].body);
        }
      } else if (val) {
        if (Inst* r = valueOf(s->cases[k].body)) {
          if (s->ty)
            writeVar(tv, cur, r);
          flagTemps(tm, pre, zero);
          br(join);
        } else {
          tempDtors.resize(tm);
        }
      } else {
        loops.push(LoopCtx{nullptr, join, nullptr, defers.n, scoped.n, scopedVars.n, tempDtors.n});
        stmt(s->cases[k].body);
        br(join);
        loops.pop();
      }
    }
    if (swDef) {
      seal(swDef);
      cur = swDef;
      for (const TempDtor& td : swTemps)
        emitDtor(td);
      br(join);
    }
    region(e0, d0, join);
    seal(join);
    cur = join;
    return val && !dst && s->ty ? readVar(tv, join) : nullptr;
  }

  RIVR_NOINLINE void stmt(Stmt* s) {
    u32 mark = scoped.n, vmark = scopedVars.n;
    if (s->k != SK::Block)
      curLoc = s->loc;
    // a branch or loop body may run any number of times
    TempEnd saved = tempEnd;
    bool line = s->k == SK::Let || s->k == SK::Assign || s->k == SK::Expr || s->k == SK::Block;
    u32 tm = tempDtors.n;
    if (saved != JOINED || !line)
      tempEnd = s->joined && fn->cxx ? JOINED : OWN;
    stmtOf(s);
    tempEnd = saved;
    if (saved != JOINED) {
      if (s->joined)
        runTempDtors(tm);
      endSlots(mark, s->k != SK::Block);
      if (s->k == SK::Block) {
        scoped.resize(mark);
        endVars(vmark);
        scopedVars.resize(vmark);
      }
    }
  }
  // multi-result call, also when Sema::virtualCall wrapped the receiver in a block
  RIVR_NOINLINE Inst* callMulti(Expr* e, Vec<Inst*>& vs) {
    if (e->k == EK::Block && e->st && e->st->k == SK::Block && e->st->body.n) {
      Stmt* b = e->st;
      Stmt* last = b->body[b->body.n - 1];
      if (last->k == SK::Expr && last->e && last->e->k == EK::Call) {
        u32 dm = defers.n, tm = tempDtors.n;
        for (u32 k = 0; k + 1 < b->body.n; k++)
          stmt(b->body[k]);
        Inst* r = call(last->e, &vs);
        runTempDtors(tm);
        runDefers(dm);
        return r;
      }
      return addr(e);
    }
    return call(e, &vs);
  }
  RIVR_NOINLINE void stmtOf(Stmt* s) {
    switch (s->k) {
    case SK::Let: {
      if (!s->ctor && s->body.n) {
        // several from a call: its results in registers or its slot's
        // fields, '_' left out
        u32 tm = tempDtors.n;
        Vec<Inst*> vs;
        Inst* src = callMulti(s->e, vs);
        for (u32 k = 0; k < s->body.n; k++)
          if (Var* v = s->body[k]->var)
            bind(v, vs.n ? vs[k] : result(src, s->e->ty, k));
        runTempDtors(tm);
        break;
      }
      u32 tm = tempDtors.n;
      Var* v = s->var;
      if (s->tail) {
        if (v->mem)
          varSlot(v);
        break;
      }
      if (v->mem) {
        varSlot(v);
        if (s->e && (s->e->k == EK::ArrayLit || s->e->k == EK::StructLit)) {
          storeLit(slotAddr(v), s->e, v->ty, varAlign(v));
        } else if (s->e && (v->ty->kind == Type::Struct || v->ty->kind == Type::Array)) {
          storeStruct(slotAddr(v), s->e, v->ty, varAlign(v));
        } else if (s->e) {
          Inst* val = rval(s->e);
          Inst* a = slotAddr(v);
          store(a, val, v->ty, typeClass(v->ty));
        } else if (v->inRet) {
          zeroRange(sretPtr, 0, v->ty->size(), v->ty->align(), v->ty->anyVol());
        } else if (v->ty->kind == Type::Array || v->ty->kind == Type::Struct) {
          zeroMem(slotAddr(v), f->slots[slotOf[v->id]].size, v->ty->anyVol(), M.wordBits / 8);
        } else {
          // a scalar: one zero of its type, like its other stores
          Inst* z = v->ty->isFloat() ? fcnst(0, ity(v->ty)) : icnst(0, ity(v->ty));
          store(slotAddr(v), z, v->ty, typeClass(v->ty));
        }
      } else {
        Inst* val = s->e ? rval(s->e) : v->ty->isFloat() ? fcnst(0, ity(v->ty))
                                                         : icnst(0, ity(v->ty));
        writeVar(v->id, cur, val);
        scopedVars.push(v->id);
        dbgValue(v->id, val);
      }
      if (tempEnd == OWN)
        runTempDtors(tm);
      break;
    }
    case SK::Assign: {
      u32 tm = tempDtors.n;
      if (s->list.n && s->op == T_ASSIGN) {
        if (s->e->ty->kind == Type::Struct || s->e->ty->kind == Type::Array) {
          Inst* src = addr(s->e);
          bool su = inUnion(s->e);
          for (u32 k = s->list.n; k--;)
            copyMem(addr(s->list[k]), src, s->list[k]->ty, s->e->ty, inUnion(s->list[k]), su);
        } else {
          Inst* val = rval(s->e);
          for (u32 k = s->list.n; k--;) {
            Expr* l = s->list[k];
            if (l->k == EK::Name && !l->var->mem) {
              writeVar(l->var->id, cur, val);
              dbgValue(l->var->id, val);
            } else {
              store(addr(l), val, l->ty, lvClass(l));
            }
          }
        }
        runTempDtors(tm);
        break;
      }
      if (s->list.n) {
        // the call first, then the targets in order; '_' (unchecked) discards
        Vec<Inst*> vs;
        Inst* src = callMulti(s->e, vs);
        for (u32 k = 0; k < s->list.n; k++) {
          Expr* t = s->list[k];
          if (!t->ty)
            continue;
          Inst* val = vs.n ? vs[k] : result(src, s->e->ty, k);
          if (t->k == EK::Name && !t->var->mem) {
            writeVar(t->var->id, cur, val);
            dbgValue(t->var->id, val);
          } else
            store(addr(t), val, t->ty, lvClass(t));
        }
        runTempDtors(tm);
        break;
      }
      Expr* l = s->lhs;
      if (l->k == EK::Name && !l->var->mem) {
        Inst* val;
        if (s->op != T_EOF) {
          Inst* old = readVar(l->var->id, cur);
          Inst* r = rval(s->e);
          val = arith(s->op, old, r, l->ty);
        } else {
          val = rval(s->e);
        }
        writeVar(l->var->id, cur, val);
        dbgValue(l->var->id, val);
      } else if (s->ctor) {
        storeStruct(addr(l), s->e, l->ty, l->ty->align(), inUnion(l));
      } else if (l->ty->kind == Type::Struct || l->ty->kind == Type::Array) {
        Inst* to = addr(l);
        copyMem(to, addr(s->e), l->ty, s->e->ty, inUnion(l), inUnion(s->e));
      } else {
        Inst* a = addr(l);
        Inst* val;
        if (s->op != T_EOF) {
          Inst* old = load(a, l->ty, lvClass(l));
          Inst* r = rval(s->e);
          val = arith(s->op, old, r, l->ty);
        } else {
          val = rval(s->e);
        }
        store(a, val, l->ty, lvClass(l));
      }
      if (tempEnd == OWN)
        runTempDtors(tm);
      break;
    }
    case SK::Expr: {
      u32 tm = tempDtors.n;
      if (s->e->ty && s->e->ty->plain()->kind == Type::Struct)
        addr(s->e);
      else
        rval(s->e);
      if (tempEnd == OWN)
        runTempDtors(tm);
      break;
    }
    case SK::If: {
      Block* e0 = cur;
      u32 d0 = defs;
      Block* join = newBlock(false);
      for (Stmt* curIf = s;;) {
        Block* th = newBlock(false);
        Block* el = curIf->else_ ? newBlock(false) : nullptr;
        branch(curIf->e, th, el ? el : join);
        seal(th);
        if (el)
          seal(el);
        cur = th;
        u32 tm = tempDtors.n;
        stmt(curIf->then_);
        runTempDtors(tm);
        br(join);
        if (!el)
          break;
        cur = el;
        if (curIf->else_->k == SK::If) {
          curIf = curIf->else_;
          continue;
        }
        tm = tempDtors.n;
        stmt(curIf->else_);
        runTempDtors(tm);
        br(join);
        break;
      }
      toEnd(join);
      region(e0, d0, join);
      seal(join);
      cur = join;
      break;
    }
    case SK::While: {
      Block* e0 = cur;
      u32 d0 = defs;
      if (s->tail) {
        Block *body = newBlock(false), *test = newBlock(false), *exit = newBlock(false);
        br(body);
        cur = body;
        loops.push(LoopCtx{test, exit, s, defers.n, scoped.n, scopedVars.n, tempDtors.n});
        stmt(s->then_);
        br(test);
        loops.pop();
        toEnd(test);
        seal(test);
        cur = test;
        branch(s->e, body, exit);
        seal(body);
        region(e0, d0, exit);
        seal(exit);
        cur = exit;
        break;
      }
      Block *head = newBlock(false), *body = newBlock(false), *exit = newBlock(false);
      Block* step = s->else_ ? newBlock(false) : head;
      br(head);
      cur = head;
      branch(s->e, body, exit);
      seal(body);
      loops.push(LoopCtx{step, exit, s, defers.n, scoped.n, scopedVars.n, tempDtors.n});
      cur = body;
      stmt(s->then_);
      br(step);
      loops.pop();
      if (s->else_) {
        seal(step);
        cur = step;
        stmt(s->else_);
        br(head);
      }
      seal(head);
      region(e0, d0, exit);
      seal(exit);
      cur = exit;
      break;
    }
    // inline for: the copies in order, continue goes to the next one
    case SK::Inline: {
      Block* e0 = cur;
      u32 d0 = defs;
      Block* exit = newBlock(false);
      for (u32 k = 0; k < s->body.n; k++) {
        Block* next = k + 1 < s->body.n ? newBlock(false) : exit;
        loops.push(LoopCtx{next, exit, s, defers.n, scoped.n, scopedVars.n, tempDtors.n});
        stmt(s->body[k]);
        br(next);
        loops.pop();
        // after the copy's blocks, which define what it uses
        toEnd(next);
        if (next != exit) {
          seal(next);
          cur = next;
        }
      }
      if (!s->body.n)
        br(exit);
      region(e0, d0, exit);
      seal(exit);
      cur = exit;
      break;
    }
    // the result first, then the deferred statements
    case SK::Return: {
      u32 tm = tempDtors.n;
      // return a, b;: in their registers (a piece each), else into their
      // struct, returned like one
      if (s->list.n && !sigOf(fn).sret) {
        Vec<Inst*> vs;
        for (u32 k = 0; k < s->list.n; k++)
          vs.push(toAbi(rval(s->list[k]), fn->ret->sd->fields[k].ty));
        leaveFn(tm, vs);
        deadBlock();
        break;
      }
      if (s->list.n) {
        Inst* tmp = slotAt(newSlot(fn->ret));
        for (u32 k = 0; k < s->list.n; k++) {
          const Field& fl = fn->ret->sd->fields[k];
          Inst* v = rval(s->list[k]);
          store(fl.off ? bin(Op::Add, tmp, cnst((i64)fl.off)) : tmp, v, fl.ty, typeClass(fl.ty));
        }
        leaveWith(tmp, tm);
        deadBlock();
        break;
      }
      if (s->e && ((s->e->k == EK::Call && s->e->builtin == BI_SRET_ADDR) || (s->e->k == EK::Name && s->e->var && s->e->var->inRet))) {
        leaveFn(tm, sretValue(), s->lhs ? s->lhs->var : nullptr);
        deadBlock();
        break;
      }
      if (s->e && fn->ret->kind == Type::Struct && retCall(s->e)) {
        deadBlock();
        break;
      }
      // (where the result holds a variable, the callee may read it)
      if (s->e && s->e->k == EK::Call && fn->ret->kind == Type::Struct && sigOf(fn).sret && !(retVar && retVar->inRet) &&
          s->e->ty->plain() == fn->ret->plain()) {
        Type* ft = s->e->fn ? s->e->fn->ty : s->e->a->ty->plain();
        bool isSret = (s->e->fn ? sigOf(s->e->fn) : *typeSigs[sigOfType(ft)]).sret;
        if (isSret) {
          call(s->e, nullptr, sretPtr);
          leaveFn(tm, sretValue());
          deadBlock();
          break;
        }
      }
      if (s->e && fn->ret->kind == Type::Struct) {
        if (sigOf(fn).sret && !defers.n && !(retVar && retVar->inRet) && s->e->ty->plain() == fn->ret->plain() &&
            (s->e->k == EK::Ctor || s->e->k == EK::StructLit)) {
          storeStruct(sretPtr, s->e, fn->ret, fn->ret->align());
          leaveFn(tm, sretValue());
          deadBlock();
          break;
        }
        u32 sl = newSlot(fn->ret);
        Inst* tmp = slotAt(sl);
        storeStruct(tmp, s->e, fn->ret, f->slots[sl].align);
        leaveWith(tmp, tm);
        deadBlock();
        break;
      }
      Inst* v = s->e ? toAbi(rval(s->e), fn->ret) : mainVoid ? cnst(0)
                                                             : nullptr;
      if (v && halves(fn->ret)) {
        leaveHalves(v, tm);
        deadBlock();
        break;
      }
      Vec<Inst*> vs;
      if (v)
        vs.push(v);
      leaveFn(tm, vs);
      deadBlock();
      break;
    }
    case SK::Switch: switchStmt(s); break;
    case SK::Break:
    case SK::Continue: {
      LoopCtx* c = &loops.back();
      if (s->then_)
        while (c->loop != s->then_)
          c--;
      else if (s->k == SK::Continue)
        while (!c->loop)
          c--;
      LoopCtx lc = *c;
      runDefers(lc.defers, nullptr, lc.tempDtors);
      endSlots(lc.scoped);
      endVars(lc.scopedVars);
      br(s->k == SK::Break ? lc.exit : lc.head);
      deadBlock();
      break;
    }
    case SK::Block: {
      u32 mark = defers.n, vmark = scopedVars.n, tm = tempDtors.n;
      u32 ehMark = ehScopes.n;
      for (Stmt* b : s->body)
        stmt(b);
      if (tempDtors.n > tm) {
        leaveBlock(tm, mark, ehMark, vmark);
        break;
      }
      runDefers(mark);
      cutDefers(mark);
      if (ehScopes.n > ehMark) {
        ehScopes.resize(ehMark);
        u16 op = ehScopes.n ? ehScopes.back().padIdx : 0;
        u16 oa = ehScopes.n ? ehScopes.back().action : 0;
        setEhState(op, oa);
      }
      break;
    }
    case SK::Defer: {
      if (s->else_) {
        endThrown(s->else_->then_);
        break;
      }
      u32 dIdx = defers.n;
      s->then_->thrown = s->thrown;
      defers.push(s->then_);
      if (f->hasEh && !inEhCleanup && mod.fnUnwindResume)
        cleanupScope(dIdx, false, [&] { stmt(s->then_); });
      break;
    }
    case SK::Try: {
      u16 outerPad = curEhPad, outerAct = curEhAction;
      Block* outerDisp = ehScopes.n ? ehScopes.back().dispatch : nullptr;
      // past an outer scope with only cleanups the chain still ends in one
      u16 nextAct = (outerPad || fn->nothrow) && !outerAct ? addEhAction(0, 0) : outerAct;
      Vec<i32> filters;
      filters.resize(s->catches.n);
      for (u32 ci = s->catches.n; ci-- > 0;) {
        i32 filt = addEhType(s->catches[ci].typeInfo);
        filters[ci] = filt;
        nextAct = addEhAction(filt, nextAct);
      }
      Block *savedCur = cur, *disp;
      u16 padIdx = landingPad(disp);
      cur = savedCur;
      ehScopes.push(EhScope{disp, nextAct, padIdx});
      curEhPad = padIdx;
      curEhAction = nextAct;
      if (!cur->term()) {
        Block* tryBlk = newBlock(true);
        br(tryBlk);
        cur = tryBlk;
      }
      stmt(s->then_);
      ehScopes.pop();
      curEhPad = outerPad;
      curEhAction = outerAct;
      Block* afterTry = newBlock(false);
      if (!cur->term())
        br(afterTry);
      cur = disp;
      Inst* sel = emit(Op::Load, slotAt(ehSelSlot));
      sel->size = M.wordBits / 8;
      for (u32 ci = 0; ci < s->catches.n; ci++) {
        Block* matchBlk = newBlock(true);
        Block* nextChk = newBlock(true);
        Inst* eq = emit(Op::Eq, sel, cnst(filters[ci]));
        condbr(eq, matchBlk, nextChk);
        cur = matchBlk;
        Inst* exPtr = emit(Op::Load, slotAt(ehPtrSlot));
        exPtr->size = M.wordBits / 8;
        Inst* obj = emit(Op::Call, exPtr);
        obj->imm = mod.fnCxaBeginCatch->index;
        obj->ty = IT_W;
        memSync();
        mem.clear();
        if (s->catches[ci].ptrVar) {
          varSlot(s->catches[ci].ptrVar);
          Inst* sv = emit(Op::Store, slotAddr(s->catches[ci].ptrVar), obj);
          sv->size = M.wordBits / 8;
        }
        stmt(s->catches[ci].body);
        if (!cur->term())
          br(afterTry);
        cur = nextChk;
      }
      emitEhResume(outerDisp);
      seal(disp);
      seal(afterTry);
      cur = afterTry;
      break;
    }
    // the runtime's call, which does not return
    case SK::Throw: {
      u32 tm = tempDtors.n;
      rval(s->e);
      tempDtors.resize(tm);
      Inst* r = emit(Op::Ret);
      r->ty = IT_VOID;
      r->imm = RET_NEVER;
      deadBlock();
      break;
    }
    case SK::Asm: {
      u32 tm = tempDtors.n;
      AsmStmt* a = s->asm_;
      u32 bi = M.asms.n;
      {
        AsmBlob& blob = M.asms.add();
        blob.vol = a->vol;
        blob.readMem = a->readMem;
        blob.clobMem = a->clobMem;
        blob.clobCC = a->clobCC;
        blob.push = a->push;
        for (const AsmCode& c : a->code) {
          u8 tmp[8];
          setN(tmp, c.val, c.bytes, M.bigEndian);
          for (u32 j = 0; j < c.bytes; j++)
            blob.bytes.push(tmp[j]);
        }
        for (const AsmOp& o : a->outs) {
          blob.outRegs.push(o.phys);
          blob.outTys.push(o.vec ? asmVector(o.e->ty->plain()).ty : ity(o.e->ty));
        }
        for (const AsmOp& o : a->ins)
          blob.inRegs.push(o.phys);
        for (const AsmClob& c : a->clobs)
          if (c.name && std::string_view(S(c.name)) != "memory" && std::string_view(S(c.name)) != "cc")
            blob.clobRegs.push(c.phys);
      }
      Vec<Inst*> ins;
      for (const AsmOp& o : a->ins) {
        Inst* v = rval(o.e);
        ins.push(o.vec ? loadPiece(v, asmVector(o.e->ty->plain()->elem->plain())) : v);
      }
      Inst* ai = emit(Op::Asm);
      ai->imm = bi;
      ai->vol = a->vol;
      ai->ty = a->outs.n ? M.asms[bi].outTys[0] : (u8)IT_VOID;
      for (Inst* v : ins)
        addArg(ai, v);
      if (a->readMem || a->clobMem || a->vol) {
        memSync();
        mem.clear();
      }
      for (u32 k = 0; k < a->outs.n; k++) {
        Inst* val = ai;
        if (k) {
          val = emit(Op::CallRes, ai);
          val->imm = k;
          val->ty = M.asms[bi].outTys[k];
        }
        Expr* l = a->outs[k].e;
        if (a->outs[k].vec) {
          storePiece(addr(l), val, asmVector(l->ty->plain()));
          continue;
        }
        val = l->ty->plain()->kind == Type::Bool ? normBits(val, 8, false) : norm(val, l->ty);
        if (l->k == EK::Name && !l->var->mem) {
          writeVar(l->var->id, cur, val);
          dbgValue(l->var->id, val);
        } else {
          store(addr(l), val, l->ty, lvClass(l));
        }
      }
      runTempDtors(tm);
      break;
    }
    case SK::Label: {
      Block* b = labelBlock(s);
      b->ehPadIdx = curEhPad;  // not that of the goto that made it
      b->ehAction = curEhAction;
      br(b);
      toEnd(b);
      cur = b;
      break;
    }
    case SK::Goto: {
      if (defers.n) {
        u32 common = 0;
        for (const LabelDefer& ld : labelDefers) {
          if (ld.label == s->then_) {
            while (common < defers.n && common < ld.n && defers[common] == labelDeferBuf[ld.off + common])
              common++;
            break;
          }
        }
        runDefers(common);
      }
      br(labelBlock(s->then_));
      deadBlock();
      break;
    }
    case SK::TypeSwitch: break;  // a Block after sema
    }
  }
  // jumps may still come from anywhere: sealed at the function's end
  Vec<Pair<Stmt*, Block*>> labels;
  struct LabelDefer {
    Stmt* label;
    u32 off, n;
  };
  Vec<LabelDefer> labelDefers;
  Vec<Stmt*> labelDeferBuf;
  Var* retVar = nullptr;  // the variable every return but of literals returns, unless retMixed
  bool retMixed = false;
  static bool hasArray(Type* t) {
    t = t->plain();
    if (t->kind == Type::Struct)
      for (const Field& fl : t->sd->fields)
        if (hasArray(fl.ty))
          return true;
    return t->kind == Type::Array;
  }
  void collectExprDefers(Expr* e, Vec<Stmt*>& curD) {
    if (!e)
      return;
    if (e->k == EK::Block || e->k == EK::If || e->k == EK::Switch)
      collectLabelDefers(e->st, curD);
    else if (e->k == EK::Binary || e->k == EK::Index)
      collectExprDefers(e->b, curD);
    collectExprDefers(e->a, curD);
    for (Expr* a : e->args)
      collectExprDefers(a, curD);
  }
  void collectLabelDefers(Stmt* s, Vec<Stmt*>& curD) {
    if (!s)
      return;
    collectExprDefers(s->e, curD);
    collectExprDefers(s->lhs, curD);
    if (s->k == SK::Assign)
      for (Expr* x : s->list)
        collectExprDefers(x, curD);
    if (s->k == SK::Asm && s->asm_) {
      for (const AsmOp& op : s->asm_->outs)
        collectExprDefers(op.e, curD);
      for (const AsmOp& op : s->asm_->ins)
        collectExprDefers(op.e, curD);
    }
    switch (s->k) {
    case SK::Block: {
      u32 m = curD.n;
      for (Stmt* b : s->body)
        collectLabelDefers(b, curD);
      curD.resize(m);
      break;
    }
    case SK::If:
      for (Stmt* c = s; c; c = c->else_) {
        if (c->k != SK::If) {
          collectLabelDefers(c, curD);
          break;
        }
        collectLabelDefers(c->then_, curD);
      }
      break;
    case SK::While:
      collectLabelDefers(s->then_, curD);
      collectLabelDefers(s->else_, curD);
      break;
    case SK::Switch:
      for (const Case& c : s->cases) {
        for (Expr* x : c.labels)
          collectExprDefers(x, curD);
        collectLabelDefers(c.body, curD);
      }
      break;
    case SK::Try:
      collectLabelDefers(s->then_, curD);
      for (const CatchClause& c : s->catches)
        collectLabelDefers(c.body, curD);
      break;
    case SK::Inline:
      for (Stmt* b : s->body)
        collectLabelDefers(b, curD);
      break;
    case SK::Defer:
      if (s->else_)
        break;
      curD.push(s->then_);
      retMixed = true;
      break;
    case SK::Return: {
      Var* v = s->e && s->e->k == EK::Name ? s->e->var : nullptr;
      if (s->e && s->e->k == EK::StructLit)
        break;
      retMixed |= !v || (retVar && retVar != v);
      retVar = v;
      break;
    }
    case SK::Label: {
      u32 off = labelDeferBuf.n;
      for (Stmt* d : curD)
        labelDeferBuf.push(d);
      labelDefers.push(LabelDefer{s, off, curD.n});
      break;
    }
    default: break;
    }
  }
  RIVR_NOINLINE Block* labelBlock(Stmt* s) {
    if (s->at < labels.n && labels[s->at].first == s)
      return labels[s->at].second;
    s->at = labels.n;
    labels.push(makePair(s, newBlock(false)));
    return labels.back().second;
  }

  // pointers tested against null that every way there has dereferenced,
  // also those a constant condition leaves out here
  RIVR_NOINLINE void nullChecks() {
    if (!warnEnabled(W_NULL_DEREFERENCE) || M.wordBits < 32)
      return;
    struct Deref {
      Inst* p;
      Block* b;
      Loc loc;
    };
    struct Check {
      Inst* p;
      Block* b;
    };
    Vec<Deref> derefs;
    Vec<Check> checks;
    Vec<u8> checked;  // by instruction
    for (Block* b : f->blocks) {
      Inst* t = b->term();
      if (!t || t->op != Op::CondBr)
        continue;
      Inst *c = res(t->args[0]), *p = c;
      if (c->op == Op::Eq || c->op == Op::Ne) {
        p = res(c->args[0]);
        if (!isC(c->args[1]) || c->args[1]->imm)
          continue;
      }
      if (checked.n <= p->id)
        checked.resize(p->id + 1);
      checked[p->id] = 1;
      checks.push(Check{p, b});
    }
    for (Block* b : f->blocks)
      for (Inst* i : b->insts) {
        if (!checks.n || i->dead || i->vol || !(i->op == Op::Load || i->op == Op::Store))
          continue;
        Inst* p = res(i->args[0]);
        i64 off = 0;
        while (p->op == Op::Add && isC(p->args[1]) && !__builtin_add_overflow(off, p->args[1]->imm, &off))
          p = res(p->args[0]);
        if (off >= 0 && off < 4096 && p->id < checked.n && checked[p->id])
          derefs.push(Deref{p, b, i->loc});
      }
    // whether the entry reaches 'to', not through dereferences of p (all
    // of them, or the one given); real: only on the ways left
    Vec<u8> seen;
    Vec<Block*> work;
    auto reaches = [&](Block* to, Inst* p, const Deref* one, bool real) {
      seen.assign(f->blocks.n, 0);
      for (const Deref& d : derefs)
        if (one ? &d == one : d.p == p)
          seen[d.b->id] = 1;
      auto go = [&](Block* b) {
        if (b && !seen[b->id]) {
          seen[b->id] = 1;
          work.push(b);
        }
      };
      work.clear();
      go(f->blocks[0]);
      while (work.n) {
        Block* b = work.back();
        work.pop();
        if (b == to)
          return true;
        for (Block* n : b->succs)
          go(n);
        if (!real && b->id < foldedTo.n)
          go(foldedTo[b->id]);
      }
      return false;
    };
    for (const Check& c : checks) {
      const Loc& l = c.b->term()->loc;
      for (const Deref& d : derefs) {
        bool before = d.p == c.p && d.loc.file == l.file && d.loc.line <= l.line &&
                      (d.loc.line < f->loc.line) == (l.line < f->loc.line);
        if (!before)
          continue;
        if (reaches(c.b, c.p, nullptr, false) || !reaches(c.b, nullptr, nullptr, true))
          break;
        if (!reaches(c.b, c.p, &d, false)) {
          f->nullChecks.push(makePair(d.loc, l));
          break;
        }
      }
    }
  }

  IRFunc* lowerFn(Func* fnc) {
    fn = fnc;
    f = M.A.make<IRFunc>();
    f->name = fn->name;
    f->section = fn->section;
    f->loc = curLoc = fn->loc;
    f->index = fn->index;
    f->cConv = fn->cConv;
    f->variadic = fn->variadic;
    f->nparams = fn->params.n;
    f->inlineHint = fn->inlineHint;
    f->softInline = fn->softInline;
    f->alwaysInline = fn->alwaysInline;
    f->noinline = fn->noinline;
    f->isConst = fn->isConst;
    f->isPure = fn->isPure;
    f->nothrow = fn->nothrow;
    f->exported = fn->pub;
    f->weak = fn->weak;
    f->alias = fn->alias;
    // main without a result exits with 0, also when a C runtime calls it
    mainVoid = fn->ret->kind == Type::Void && std::string_view(S(fn->name)) == "main";
    f->retVal = fn->ret->kind != Type::Void || mainVoid;
    f->retTy = mainVoid ? (u8)IT_W : ity(fn->ret);
    labelDefers.clear();
    labelDeferBuf.clear();
    retVar = nullptr;
    retMixed = fn->body->tail;
    {
      Vec<Stmt*> curD;
      collectLabelDefers(fn->body, curD);
    }
    // a result in memory is built there; small structs without arrays are better off in registers
    if (Var* v = retVar; M.level && v && !retMixed && v->mem && !v->param && !v->global && v->ty->plain() == fn->ret->plain() &&
                         !v->align && !v->ty->anyVol() && sigOf(fn).sret && (hasArray(v->ty) || v->ty->size() > 32))
      v->inRet = true;
    nvars = fn->vars.n;
    varTy.clear();
    for (Var* v : fn->vars)
      varTy.push(ity(v->ty));
    if (M.debug && fn->ret->kind != Type::Void)
      f->dbgRet = (i32)dbgType(fn->ret);
    if (M.debug)
      for (Var* v : fn->vars) {
        DbgVar& d = f->dbgVars.add();
        d.name = v->name;
        d.type = dbgType(v->inRet && v->ty->ptrTo ? v->ty->ptrTo : v->ty);
        d.loc = v->loc;
        d.param = v->param;
      }
    slotOf.clear();
    scoped.clear();
    scopedVars.clear();
    isVar.clear();
    slotOf.resize(nvars);
    loops.clear();
    defers.clear();
    out = WayOut();
    tempDtors.clear();
    tempEnd = OWN;
    foldedTo.clear();
    ehScopes.clear();
    curEhPad = 0;
    curEhAction = 0;
    ehPtrSlot = ~0u;
    ehSelSlot = ~0u;
    inEhCleanup = false;
    if (hasEhStmt(fn->body) && mod.fnUnwindResume) {
      f->hasEh = true;
      bool hasTry = false;
      auto markVar = [](Var* v) {
        if (v && !v->global && v->ty && v->ty->kind != Type::Void)
          v->mem = true;
      };
      auto markE = [&](auto& selfE, auto& selfS, Expr* e, bool inH) -> void {
        if (!e)
          return;
        if (inH && (e->k == EK::Name || e->k == EK::Addr) && !e->fn && e->var)
          markVar(e->var);
        selfE(selfE, selfS, e->a, inH);
        if (e->k == EK::Binary || e->k == EK::Index)
          selfE(selfE, selfS, e->b, inH);
        for (Expr* a : e->args)
          selfE(selfE, selfS, a, inH);
        if (e->k == EK::If || e->k == EK::Block || e->k == EK::Switch)
          selfS(selfS, selfE, e->st, inH);
      };
      auto markS = [&](auto& selfS, auto& selfE, Stmt* s, bool inH) -> void {
        if (!s)
          return;
        switch (s->k) {
        case SK::Defer:
          selfS(selfS, selfE, s->then_, true);
          return;
        case SK::Try:
          hasTry = true;
          return;
        case SK::Block:
        case SK::Inline:
          for (Stmt* b : s->body)
            selfS(selfS, selfE, b, inH);
          return;
        case SK::If:
        case SK::While:
          selfE(selfE, selfS, s->e, inH);
          selfS(selfS, selfE, s->then_, inH);
          selfS(selfS, selfE, s->else_, inH);
          return;
        case SK::Switch:
          selfE(selfE, selfS, s->e, inH);
          for (Case& c : s->cases) {
            for (Expr* v : c.labels)
              selfE(selfE, selfS, v, inH);
            selfS(selfS, selfE, c.body, inH);
          }
          return;
        case SK::Assign:
          selfE(selfE, selfS, s->lhs, inH);
          for (Expr* l : s->list)
            selfE(selfE, selfS, l, inH);
          selfE(selfE, selfS, s->e, inH);
          return;
        case SK::Let:
          if (inH && s->var)
            markVar(s->var);
          for (Stmt* b : s->body)
            selfS(selfS, selfE, b, inH);
          selfE(selfE, selfS, s->e, inH);
          return;
        case SK::Expr:
        case SK::Return:
          selfE(selfE, selfS, s->e, inH);
          for (Expr* r : s->list)
            selfE(selfE, selfS, r, inH);
          return;
        case SK::Asm:
          if (s->asm_) {
            for (const AsmOp& o : s->asm_->outs)
              selfE(selfE, selfS, o.e, inH);
            for (const AsmOp& o : s->asm_->ins)
              selfE(selfE, selfS, o.e, inH);
          }
          return;
        default: return;
        }
      };
      markS(markS, markE, fn->body, false);
      if (hasTry)
        for (Var* v : fn->vars)
          markVar(v);
      u32 wb = M.wordBits / 8;
      ehPtrSlot = addSlot(wb, wb);
      ehSelSlot = addSlot(wb, wb);
    }
    vnReset();
    ssaReset();
    mem.clear();
    memBlock = nullptr;
    layout.clear();
    layout.push(Link{0, 0});
    cur = newBlock(true);
    // the parameters as the calling convention passes them
    AbiSig& sig = sigOf(fn);
    callSig(sig, f->abi);
    f->abi.variadic = fn->variadic;
    Vec<Inst*> pargs;
    auto arg = [&](u8 ty) {
      Inst* a = emit(Op::Arg);
      a->imm = f->paramTy.n;
      a->ty = ty;
      f->paramTy.push(ty);
      return a;
    };
    sretPtr = sig.sret ? arg(IT_W) : nullptr;
    f->sret = sig.sret;
    for (AbiPart& p : sig.params)
      for (AbiPiece& x : p.pieces)
        pargs.push(arg(x.ty));
    f->nparams = f->paramTy.n;
    u32 q = 0;
    for (u32 k = 0; k < fn->params.n; k++) {
      Var* v = fn->params[k].var;
      const AbiPart& p = sig.params[k];
      if (v->ty->kind == Type::Struct) {
        varSlot(v);
        Inst* sa = slotAddr(v);
        if (p.indirect)
          copyMem(sa, pargs[q++], v->ty, v->ty);
        else
          for (const AbiPiece& x : p.pieces)
            storePiece(sa, pargs[q++], x);
        continue;
      }
      if (halves(v->ty)) {
        Inst* sa = p.indirect ? pargs[q++] : slotAt(newSlot(v->ty));
        for (const AbiPiece& x : p.pieces)
          if (!p.indirect)
            storePiece(sa, pargs[q++], x);
        bind(v, load(sa, v->ty, typeClass(v->ty)));
        continue;
      }
      Inst* a = pargs[q++];
      if (v->ty->kind == Type::Ptr) {
        a->tc = v->restr && !v->mem ? 2 : 1;
        M.restricts |= a->tc == 2;
      }
      // conventions that extend narrow arguments deliver signed ones sign
      // extended from their width, unsigned ones zero extended (RV64: but
      // 32-bit ones sign extended)
      if (isAddr(v->ty) && M.ptrBits < M.wordBits) {  // extended as rivr's values
        a->sign = M.ptrSigned;
        a->size = (u8)(M.ptrBits / 8);
      }
      if (M.abiExt != ABI_EXT_NONE && v->ty->isInt() && v->ty->bits <= 32 && a->ty == IT_W) {
        a->sign = v->ty->sign || rvU32(v->ty);
        a->size = (u8)(v->ty->bits / 8);
      }
      if (a->ty != ity(v->ty) && !half(v->ty))
        a = bits(a, ity(v->ty), p.pieces[0].size);
      a = fromAbi(a, v->ty);
      if (v->mem) {
        varSlot(v);
        Inst* sa = slotAddr(v);
        store(sa, a, v->ty, typeClass(v->ty));
      } else {
        writeVar(v->id, cur, a);
        dbgValue(v->id, a);
      }
    }
    // the value ending the body of a function with a result is returned
    Inst* tail = nullptr;
    if (fn->ret->kind == Type::Struct && fn->body->tail) {
      // an aggregate ending the body is returned like with return
      Stmt* b = fn->body;
      Stmt* last = b->k == SK::Block ? b->body[b->body.n - 1] : b;
      if (last->k == SK::Expr && last->e->k == EK::Call && last->e->ty->sd->multi && !sigOf(fn).sret) {
        if (b->k == SK::Block)
          for (u32 k = 0; k + 1 < b->body.n; k++)
            stmt(b->body[k]);
        if (!cur->term())
          retCall(last->e);
      } else if (sigOf(fn).sret && !retMixed && !(retVar && retVar->inRet) && last->k == SK::Expr &&
                 last->e->ty->plain() == fn->ret->plain() && (last->e->k == EK::Ctor || last->e->k == EK::StructLit)) {
        if (b->k == SK::Block)
          for (u32 k = 0; k + 1 < b->body.n; k++)
            stmt(b->body[k]);
        if (!cur->term()) {
          u32 tm = tempDtors.n;
          storeStruct(sretPtr, last->e, fn->ret, fn->ret->align());
          leaveFn(tm, sretValue());
        }
      } else {
        u32 sl = newSlot(fn->ret);
        Inst* tmp = slotAt(sl);
        storeStmt(tmp, b, fn->ret, f->slots[sl].align);
        if (!cur->term()) {
          runDefers(0);
          retPieces(tmp, fn->ret, fn->ret);
        }
      }
      cutDefers(0);
      tempDtors.clear();
    } else if (fn->ret->kind != Type::Void && fn->body->tail) {
      tail = valueOf(fn->body);
    } else {
      stmt(fn->body);
    }
    if (fn->body->k == SK::Block && fn->body->end.line)
      curLoc = fn->body->end;
    if (tail && !cur->term()) {
      Inst* v = toAbi(tail, fn->ret);
      if (halves(fn->ret)) {
        leaveHalves(v, 0);
      } else {
        runDefers(0);
        Vec<Inst*> vs;
        vs.push(v);
        emitRet(vs);
      }
    }
    if (!cur->term()) {
      runDefers(0);
      Inst* r = mainVoid ? emit(Op::Ret, cnst(0)) : emit(Op::Ret);
      r->ty = IT_VOID;
      if (f->retVal && !mainVoid)
        r->imm = 1;  // missing return marker
    }
    cutDefers(0);
    for (auto& l : labels)
      seal(l.second);
    labels.clear();
    layBlocks();
    nullChecks();
    irCleanup(f);
    if (f->hasEh)
      demoteOverPads(M, f);
    for (Block* b : f->blocks) {
      Inst* t = b->term();
      if (t && t->op == Op::Ret && t->imm == 1)
        errorAt(fn->loc, "missing return at end of '%s'", S(fn->name));
      if (fn->nothrow && !b->ehPadIdx)
        for (Inst* i : b->insts)
          i->vol |= i->op == Op::CallInd || (i->op == Op::Call && !mod.funcs[(u32)i->imm]->nothrow);
    }
    return f;
  }
};

// functions and objects are lowered into a module of their own when the
// evaluation reaches them
struct Constants final : ConstEval, ConstSource {
  IRModule M;
  Module& mod;
  ConstHooks& hooks;
  Lower L;
  Vec<Lower::Owner> owners;

  Constants(Module& m, const Target& T, ConstHooks& h) : mod(m), hooks(h), L(M, m) {
    M.wordBits = T.wordBits();
    M.ptrBits = T.ptrBits();
    M.ptrSigned = T.ptrSigned;
    M.bigEndian = T.bigEndian;
    M.longDouble = T.longDouble;
    M.cc = T.cc;
    M.libCalls = true;  // (no value either way)
    M.abiExt = T.abiExt;
    M.regStack = T.regStack;
    M.stackAlign = T.stackAlign;
    M.slotAlign = 1u << 30;
    M.level = 0;
    M.wrapv = m.wrapv;
    L.owners = &owners;
    L.hooks = &h;
    M.vec.casts = false;  // (it evaluates no vector values)
    M.globals.add();
    L.constFlag = L.own(nullptr, 0);
  }
  IRFunc* lower(Func* f) {
    IRFunc* r = L.lowerFn(f);
    for (Type* t : L.sigTypes)
      t->sigIndex = 0;
    L.sigTypes.clear();
    L.typeSigs.clear();
    M.sigs.clear();
    return r;
  }
  void func(u32 i) override {
    if (i >= M.funcs.n)
      M.funcs.resize(mod.funcs.n);
    Func* f = mod.funcs[i];
    if (!f->body)
      hooks.define(f);
    if (f->checked && f->body && !f->replaceable && !isAllocation(S(f->name))) {
      M.funcs[i] = lower(f);
    } else if (!M.funcs[i]) {
      M.funcs[i] = M.A.make<IRFunc>();
      M.funcs[i]->name = f->name;
      M.funcs[i]->weak = f->weak;
    }
  }
  void global(u32 i) override {
    Var* v = owners[i].var;
    Expr* e = v && !v->tls ? hooks.value(v) : nullptr;
    if (!e)
      return;
    const u64 size = v->ty->size(), end = Lower::flexEnd(e);
    Global& g = M.globals[i];
    g.undef = false;
    g.sect = Global::RODATA;
    g.size = end > size ? end : size;
    g.data.assign((u32)g.size, 0);
    L.encode(e, v->ty, i, 0);
  }
  bool run(Func& f, Var& to, bool where, u32 steps, ConstData& out) override {
    f.index = ~0u;
    IRFunc* ir = lower(&f);
    const u32 id = L.idOf(&to);
    M.globals[id].undef = false;
    M.globals[id].sect = Global::BSS;
    Global& flag = M.globals[L.constFlag];
    flag.sect = Global::RODATA;
    flag.undef = !where;
    flag.size = 1;
    flag.data.assign(1, 1);
    Global r;
    const bool ok = evalConst(M, ir, id, steps, *this, r);
    owners[id] = Lower::Owner();
    if (!ok)
      return false;
    out.data = std::move(r.data);
    for (const GlobalRef& x : r.refs) {
      const Lower::Owner o = x.func ? Lower::Owner() : owners[x.index];
      if (!x.func && !o.any)
        return false;
      out.refs.push(ConstData::Ref{x.off, x.func ? mod.funcs[x.index] : nullptr, o.var, o.str, x.addend});
    }
    return true;
  }
};

}  // namespace

ConstEval* newConstEval(Module& m, const Target& T, ConstHooks& hooks) { return new Constants(m, T, hooks); }

void lowerModule(Module& m, IRModule& M) {
  M.emitEhFrame = m.emitEhFrame;
  M.texts = std::move(m.texts);
  Lower L(M, m);
  L.globals(m);
  Sym mainSym = strtab.intern("main");
  Vec<IRFunc*> weakDefs;
  for (Func* fn : m.funcs) {
    if (fn->replaceable && fn->checked && fn->body)
      weakDefs.push(L.lowerFn(fn));
    if (!fn->checked || !fn->body || fn->replaceable) {
      IRFunc* stub = M.A.make<IRFunc>();
      stub->name = fn->name;
      stub->section = fn->section;
      stub->loc = fn->loc;
      stub->index = fn->index;
      stub->undef = fn->undef;
      stub->text = fn->text;
      stub->textOff = fn->textOff;
      stub->textSize = fn->textSize;
      stub->exported = fn->pub;
      stub->weak = fn->weak;
      stub->isConst = fn->isConst;
      stub->isPure = fn->isPure;
      stub->nothrow = fn->nothrow;
      stub->cConv = fn->cConv;
      // a C function another object defines
      if (fn->used && fn->ty && (!fn->body || fn->replaceable)) {
        L.callSig(L.sigOf(fn), stub->abi);
        stub->abi.variadic = fn->ty->variadic;
      }
      M.funcs.push(stub);
    } else {
      M.funcs.push(L.lowerFn(fn));
    }
    if (fn->name == mainSym && fn->body) {
      M.mainIdx = fn->index;
      M.hasMain = true;
    }
  }
  for (IRFunc* f : weakDefs) {
    f->index = M.funcs.n;
    f->replaceable = true;
    M.funcs.push(f);
  }
  Vec<StaticInit> inits;
  for (const Module::StaticInit& s : m.staticInits)
    inits.push(StaticInit{s.fn->index, s.var->id, s.isConst, s.readOnly});
  evalInits(M, inits);
}
