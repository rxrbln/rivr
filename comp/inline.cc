// rivr - function inlining
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Bottom-up over the call graph (strongly connected components, callees
// first), a call to a function outside the caller's component becomes a
// copy of the callee's IR: for callees small for how often their site
// runs, for a function called once in a program, and for 'inline' hints.
// Recursion is never inlined. The copy keeps its source positions under a
// new inline site and its variables, so debug information describes
// inlined frames.
#include "abi.h"
#include "opt.h"
#include <math.h>

namespace {

const u32 SMALL = 40;              // callees up to this cost are inlined in a loop's body,
const u32 SITE_FREQ = 8;           // which counts this many runs of a site outside loops
const u32 SOFT_SMALL = 3 * SMALL;  // C's 'inline' functions
const u32 GROWTH = 4000;           // a caller grows to at most this cost
const u32 HINT_GROWTH = 20000;     // and for 'inline' hints
const u32 SIZE_SMALL = 8;          // -Os: about what a call sequence costs
const u32 TINY_SMALL = 5;          // -Oz: only trivial getters/wrappers
const u32 SPEEDUP = 8;             // a call sequence worth its callee's copy: 1/8 of the time
const u32 PTR_DEPTH = 4;           // calls an address is followed through
const u32 SPEC_MAX = 400;          // max callee cost for specialization
const u32 SPEC_CLONES = 4;         // max specialized clones per callee

const u32 SITE_MAX = 8 * SMALL;  // cost limit for call-site analysis and loop bonuses

bool isTailCall(Inst* call) {
  Block* b = call->bb;
  bool seen = false;
  Inst* t = nullptr;
  for (Inst* i : b->insts) {
    if (i->dead || i->op == Op::DbgValue || i->op == Op::SlotEnd)
      continue;
    if (i == call) {
      seen = true;
      continue;
    }
    if (!seen)
      continue;
    t = i;
    break;
  }
  if (!t)
    return false;
  if (t->op == Op::Br) {
    Block* j = t->tgt[0];
    t = j->term();
    if (!t || t->op != Op::Ret || t->imm == RET_NEVER)
      return false;
    for (Inst* i : j->insts)
      if (!i->dead && i != t && i->op != Op::Phi && i->op != Op::DbgValue)
        return false;
    if (t->args.n == 0)
      return call->ty == IT_VOID;
    if (t->args.n != 1)
      return false;
    Inst* r = t->args[0];
    if (r == call)
      return true;
    if (r->op == Op::Phi && r->bb == j)
      for (u32 k = 0; k < j->preds.n; k++)
        if (j->preds[k] == b)
          return r->args[k] == call;
    return false;
  }
  if (t->op != Op::Ret || t->imm == RET_NEVER)
    return false;
  return t->args.n == 0 ? call->ty == IT_VOID : t->args.n == 1 && t->args[0] == call;
}

bool isRodataAddr(const IRModule& M, Inst* p) {
  if (p->op == Op::Add && p->args[1]->op == Op::Const)
    p = p->args[0];
  return p->op == Op::Global && (u64)p->imm < M.globals.n && M.globals[(u32)p->imm].sect == Global::RODATA;
}

bool hasOwnFrame(const IRFunc* g) {
  if (g->variadic || g->hasAlloca || g->hasEh || g->hasTraps || g->returnsTwice)
    return true;
  for (Block* b : g->blocks)
    for (Inst* i : b->insts)
      if (!i->dead && (i->op == Op::Bsp || i->op == Op::Alloca || i->op == Op::StackSave || i->op == Op::StackRestore))
        return true;
  return false;
}

RIVR_NOINLINE u32 instCost(const IRModule& M, Inst* i) {
  switch (i->op) {
  case Op::DbgValue:
  case Op::Const:
  case Op::Arg:
  case Op::Slot:
  case Op::SlotEnd:
  case Op::Global:
  case Op::Br:
  case Op::Phi: return 0;
  case Op::Load: return isRodataAddr(M, i->args[0]) ? 0 : 1;
  case Op::Add:
    if (i->args[0]->op == Op::Global && i->args[1]->op == Op::Const && isRodataAddr(M, i)) {
      bool onlyLoad = false;
      for (Inst* u : i->users) {
        if (u->dead || u->op == Op::DbgValue)
          continue;
        if (u->op != Op::Load) {
          onlyLoad = false;
          break;
        }
        onlyLoad = true;
      }
      if (onlyLoad)
        return 0;
    }
    return 1;
  case Op::Call:
  case Op::CallInd: return 1 + i->args.n;
  // 64-bit signed-u32 ABIs (RV64/MIPS64/Alpha) wrap 32-bit args/returns in sext32/zext32
  case Op::SExt:
  case Op::ZExt:
    if (M.wordBits == 64 && i->imm == 32) {
      Op aop = i->args[0]->op;
      if (aop == Op::Arg || aop == Op::Const || aop == Op::Call)
        return 0;
      Inst* sole = nullptr;
      for (Inst* u : i->users) {
        if (u->dead || u->op == Op::DbgValue)
          continue;
        if (sole || (u->op != Op::Call && u->op != Op::Ret))
          return 1;
        sole = u;
      }
      if (sole)
        return 0;
    }
    return 1;
  default: return 1;
  }
}

static bool coldTrap(Block* b) {
  Inst* t = b->term();
  return t && t->op == Op::Ret && t->imm == RET_NEVER;
}

static bool coldGuard(Block* b) {
  if (!b->preds.n)
    return false;
  if (b->rare)
    return true;
  for (Block* p : b->preds) {
    Inst* pt = p->term();
    if (!pt || pt->op != Op::CondBr || !pt->aux || pt->tgt[0] == pt->tgt[1])
      return false;
    u32 prob = pt->tgt[0] == b ? (pt->aux - 1) : (1000 - (pt->aux - 1));
    if (prob > 5)
      return false;
  }
  return true;
}

u32 cost(const IRModule& M, IRFunc* f) {
  u32 c = 0;
  for (Block* b : f->blocks) {
    if (!M.size && (coldTrap(b) || (coldGuard(b) && b->term() && b->term()->op == Op::Ret))) {
      c++;
      continue;
    }
    u32 bc = 0;
    for (Inst* i : b->insts)
      if (!i->dead)
        bc += instCost(M, i);
    c += (!M.size && coldGuard(b)) ? (bc + 3) / 4 : bc;
  }
  return c;
}

// cost of one run of f by its blocks' frequencies (a profile's counts where
// f has them), a call the call sequence; runs: by block, how often it runs
// in SITE_FREQ iterations of its innermost loop, outside loops per run of f
static double timeOf(IRModule& M, IRFunc* f, Vec<double>& freq, Vec<double>* runs = nullptr) {
  Opt& opt = getOpt(M, f);
  if (M.hasPgo && f->pgoCounts.n == f->blocks.n) {
    freq.clear();
    for (u64 c : f->pgoCounts)
      freq.push(f->pgoEntry ? (double)c / f->pgoEntry : 0);
    if (runs) {
      opt.dominators();
      opt.loopForest();
    }
  } else
    opt.frequencies(freq);
  if (runs) {
    // a loop's header runs most often of the blocks not in a loop inside it
    Vec<double> head;
    head.assign(opt.loopBlocks.n, 0);
    for (u32 k = 0; k < freq.n; k++)
      if (opt.innermost[k] >= 0)
        head[(u32)opt.innermost[k]] = std::max(head[(u32)opt.innermost[k]], freq[k]);
    runs->clear();
    for (u32 k = 0; k < freq.n; k++) {
      double h = opt.innermost[k] >= 0 ? head[(u32)opt.innermost[k]] : 1;
      runs->push((opt.innermost[k] >= 0 ? SITE_FREQ : 1) * (freq[k] < h ? freq[k] / h : 1));
    }
  }
  double t = 0;
  for (Block* b : f->blocks)
    for (Inst* i : b->insts)
      if (!i->dead)
        t += freq[b->id] * (instCost(M, i) + (i->op == Op::Call || i->op == Op::CallInd ? SIZE_SMALL : 0));
  return t;
}

struct Binding {
  u32 param;
  Op op;
  i64 value;

  bool operator==(const Binding& b) const { return param == b.param && op == b.op && value == b.value; }
};

struct SpecEntry {
  static constexpr bool relocatable = true;
  Vec<Binding> spec;
  IRFunc* fn = nullptr;
};

struct Inliner {
  IRModule& M;
  Vec<u32> ccSeen, ccKnown;
  Vec<u8> isLeaf;
  Vec<i64> ccVal;
  Vec<Block*> ccWork;
  u32 ccGen = 0;
  Vec<Block*> inlBm;
  Vec<Inst*> inlIm, inlPieces, inlSpliced;
  Vec<Pair<Block*, Inst*>> inlRets;
  bool hasBuildError = false;
  explicit Inliner(IRModule& m) : M(m) {}

  bool constantArg(Inst* a, i64& v) const {
    if (a->op == Op::Const) {
      v = a->imm;
      return true;
    }
    if ((a->op == Op::SExt || a->op == Op::ZExt) && a->args[0]->op == Op::Const) {
      Inst* x = a->args[0];
      return foldUnary(a->op, a->ty, x->ty, x->imm, a->imm, a->sign, M.wordBits, v);
    }
    return false;
  }

  // cost of g's blocks reachable under call's constant arguments
  RIVR_NOINLINE u32 callCost(IRFunc* g, Inst* call, u32 full, u64 params = 0) {
    if (g->blocks.n <= 1 || full <= TINY_SMALL || (!params && full > SITE_MAX))
      return full;
    i64 value;
    bool hasConst = false;
    for (Inst* a : call->args)
      if (constantArg(a, value)) {
        hasConst = true;
        break;
      }
    if (!hasConst)
      return full;
    for (u32 k = 0; k < g->blocks.n; k++)
      g->blocks[k]->id = k;
    if (!++ccGen) {
      ccSeen.fill(0);
      ccKnown.fill(0);
      ccGen = 1;
    }
    if (ccSeen.n < g->blocks.n)
      ccSeen.resize(g->blocks.n);
    if (ccKnown.n < g->nextId)
      ccKnown.resize(g->nextId);
    if (ccVal.n < g->nextId)
      ccVal.resize(g->nextId);
    ccWork.clear();
    u32 gen = ccGen;
    auto push = [&](Block* b) {
      if (b && ccSeen[b->id] != gen) {
        ccSeen[b->id] = gen;
        ccWork.push(b);
      }
    };
    push(g->blocks[0]);
    u32 c = 0;
    for (u32 wi = 0; wi < ccWork.n; wi++) {
      Block* b = ccWork[wi];
      if (!M.size && coldTrap(b)) {
        c++;
        continue;
      }
      for (Inst* i : b->insts) {
        if (i->dead)
          continue;
        c += instCost(M, i);
        if (i->op == Op::Const) {
          ccKnown[i->id] = gen;
          ccVal[i->id] = i->imm;
        } else if (i->op == Op::Arg && (u64)i->imm < call->args.n && constantArg(call->args[(u32)i->imm], value) &&
                   (!params || ((u64)i->imm < 64 && (params >> i->imm & 1)))) {
          ccKnown[i->id] = gen;
          ccVal[i->id] = value;
        } else if (i->args.n == 1 && ccKnown[i->args[0]->id] == gen) {
          i64 r;
          if (foldUnary(i->op, i->ty, i->args[0]->ty, ccVal[i->args[0]->id], i->imm, i->sign, M.wordBits, r)) {
            ccKnown[i->id] = gen;
            ccVal[i->id] = r;
          }
        } else if (i->args.n == 2 && ccKnown[i->args[0]->id] == gen && ccKnown[i->args[1]->id] == gen) {
          i64 r;
          if (foldBinary(i->op, i->args[0]->ty, ccVal[i->args[0]->id], ccVal[i->args[1]->id], M.wordBits, r, (u32)i->imm)) {
            ccKnown[i->id] = gen;
            ccVal[i->id] = r;
          }
        }
        // Credit the argument setup a forwarded constant can eliminate in a leaf.
        if (!M.size && i->op == Op::Call && isLeaf.n && isLeaf[(u32)i->imm])
          for (Inst* a : i->args)
            if (ccKnown[a->id] == gen && paramBit(a))
              c--;
      }
      Inst* t = b->term();
      if (!t)
        continue;
      if (t->op == Op::CondBr && ccKnown[t->args[0]->id] == gen) {
        push(t->tgt[ccVal[t->args[0]->id] ? 0 : 1]);
      } else if (t->op == Op::Switch && ccKnown[t->args[0]->id] == gen && b->succs.n) {
        i64 v = ccVal[t->args[0]->id];
        Block* dst = b->succs[0];
        for (u32 k = 1; k < t->args.n && k < b->succs.n; k++)
          if (t->args[k]->op == Op::Const && t->args[k]->imm == v) {
            dst = b->succs[k];
            break;
          }
        push(dst);
      } else {
        for (Block* s : b->succs)
          push(s);
      }
    }
    return c < full ? c : full;
  }

  Inst* make(IRFunc* f, Block* b, Op op, u8 ty, Loc loc) { return f->newInst(op, ty, b, loc); }
  Block* block(IRFunc* f, const Block* like) { return f->newBlock(like, true, false); }

  // clones `blocks` into `dst` (using block map `bm` and inst map `im`);
  // `onInst(nb, i)` returns false to use the default irCloneInst, `keepPred` filters preds, `wire(sb, i)` attaches operands
  template <class F1, class F2, class F3>
  static void cloneRegion(IRFunc* dst, const Vec<Block*>& blocks, const Vec<Block*>& bm, Vec<Inst*>& im,
                          F1&& onInst, F2&& keepPred, F3&& wire) {
    for (Block* sb : blocks) {
      Block* nb = bm[sb->id];
      nb->called |= sb->called;
      if (sb->insts.n)
        nb->insts.reserve(nb->insts.n + sb->insts.n);
      if (sb->preds.n)
        nb->preds.reserve(sb->preds.n);
      if (sb->succs.n)
        nb->succs.reserve(sb->succs.n);
      for (Inst* i : sb->insts)
        if (!i->dead && !onInst(nb, i)) {
          Inst* c = irCloneInst(dst, i, nb, &bm, true);
          im[i->id] = c;
        }
      for (Block* p : sb->preds)
        if (keepPred(p))
          nb->preds.push(bm[p->id]);
      for (Block* s : sb->succs)
        nb->succs.push(bm[s->id]);
    }
    for (Block* sb : blocks)
      for (Inst* i : sb->insts)
        if (!i->dead)
          wire(sb, i);
  }

  RIVR_NOINLINE void emitSlotEnds(IRFunc* f, Block* nb, Vec<Inst*>& dst, u32 slotBase, Loc loc) {
    for (u32 s = slotBase; s < f->slots.n; s++) {
      Inst* e = make(f, nb, Op::SlotEnd, IT_VOID, loc);
      e->imm = s;
      dst.push(e);
    }
  }

  RIVR_NOINLINE static void copyAbiMeta(CallSig& dst, const Vec<ArgLoc>& locs, const Vec<ArgLoc>& rets,
                                        const Vec<u32>& locFirst, u32 argStack, u32 pop) {
    for (ArgLoc x : locs)
      dst.locs.push(x);
    for (ArgLoc x : rets)
      dst.rets.push(x);
    for (u32 x : locFirst)
      dst.locFirst.push(x);
    dst.argStack = argStack;
    dst.pop = pop;
  }

  RIVR_NOINLINE bool inlineCall(IRFunc* f, Inst* call, IRFunc* g) {
    if (g->blocks[0]->preds.n)
      fatal("internal: inlined entry block with predecessors");
    Block* b = call->bb;
    u32 at = b->insts.n;
    while (at > 0 && b->insts[at - 1] != call)
      at--;
    at--;
    Inst* callSp = nullptr;
    for (u32 k = at + 1; k < b->insts.n; k++) {
      Inst* ni = b->insts[k];
      if (ni->dead || ni->op == Op::CallRes)
        continue;
      if (ni->op == Op::Safepoint)
        callSp = ni;
      break;
    }

    // sites, slots and variables of the copy follow the caller's
    bool keepSites = M.debug || M.keepPlaces || hasBuildError;
    u32 site = 0, siteBase = 0;
    if (keepSites) {
      site = f->sites.n + 1;
      f->sites.push(InlineSite{g->index, call->loc, call->loc.site});
      siteBase = f->sites.n;
    }
    auto mapSite = [&](u32 s) { return keepSites ? (s ? siteBase + s : site) : 0u; };
    if (keepSites)
      for (InlineSite s : g->sites) {
        s.parent = mapSite(s.parent);
        s.call.site = mapSite(s.call.site);
        f->sites.push(s);
      }
    u32 slotBase = f->slots.n, varBase = f->dbgVars.n;
    for (Slot& s : g->slots)
      f->slots.push(s);
    if (M.debug)
      for (DbgVar v : g->dbgVars) {
        v.site = mapSite(v.site);
        if (v.slot >= 0)
          v.slot += (i32)slotBase;
        f->dbgVars.push(v);
      }

    Vec<Inst*>& im = inlIm;
    if (im.n < g->nextId)
      im.resize(g->nextId);
    for (Inst* i : g->blocks[0]->insts)
      if (!i->dead && i->op == Op::Arg) {
        if ((u32)i->imm < call->args.n)
          im[i->id] = call->args[(u32)i->imm];
        else if (isVecTy(i->ty)) {
          u8 sty = i->ty == IT_VF32 ? (u8)IT_F32 : i->ty == IT_VF64 ? (u8)IT_F64
                                                                    : (u8)IT_W;
          Inst* z = make(f, b, Op::Const, sty, call->loc);
          z->imm = 0;
          b->insts.insert(at++, z);
          Inst* v = make(f, b, Op::VSplat, i->ty, call->loc);
          addArg(v, z);
          b->insts.insert(at++, v);
          im[i->id] = v;
        } else {
          Inst* z = make(f, b, Op::Const, i->ty, call->loc);
          z->imm = 0;
          b->insts.insert(at++, z);
          im[i->id] = z;
        }
      }

    auto finishCall = [&](auto&& result, bool hasRet) {
      Vec<Inst*>& pieces = inlPieces;
      pieces.clear();
      for (Inst* u : call->users)
        if (u->op == Op::CallRes)
          pieces.push(u);
      for (Inst* u : pieces) {
        if (hasRet)
          replaceAllUses(u, result((u32)u->imm, u->ty));
        removeUser(call, u);
        u->args.clear();
        u->dead = true;
        irEpoch++;
      }
      Inst* val = hasRealUser(call) && hasRet ? result(0, call->ty) : nullptr;
      dropArgs(call);
      if (val)
        replaceAllUses(call, val);
      else {
        for (Inst* u : call->users)
          if (u->op == Op::DbgValue) {
            for (Inst* a : u->args)
              if (a != call)
                removeUser(a, u);
            u->args.reset();
          }
        call->users.reset();
      }
      call->dead = true;
      if (callSp) {
        dropArgs(callSp);
        callSp->dead = true;
        Block* spb = callSp->bb;
        for (u32 k = 0; k < spb->insts.n; k++)
          if (spb->insts[k] == callSp) {
            if (k + 1 < spb->insts.n)
              memmove(spb->insts.p + k, spb->insts.p + k + 1, (size_t)(spb->insts.n - k - 1) * sizeof(Inst*));
            spb->insts.n--;
            break;
          }
      }
      irEpoch++;
    };

    auto cloneInlined = [&](Block* nb, Inst* i, const Vec<Block*>* bm, Vec<Inst*>& dst) {
      Loc loc = i->loc;
      loc.site = mapSite(loc.site);
      Inst* c = irCloneInst(f, i, nb, bm);
      c->loc = loc;
      if (!hasTgt(i->op)) {
        if (i->op == Op::Slot || i->op == Op::SlotEnd)
          c->imm += slotBase;
        if (i->op == Op::DbgValue)
          c->imm += varBase;
        // CALL_TAIL is a guarantee about the callee's frame, not the caller's
        if ((i->op == Op::Call || i->op == Op::CallInd) && !(call->aux & CALL_TAIL))
          c->aux &= ~CALL_TAIL;
        if (i->op == Op::Call && bm) {
          if (const IRFunc::CallDeopt* cd = g->callDeoptEntry(i)) {
            Block* preB = (cd->pre && cd->pre->id < g->blocks.n && g->blocks[cd->pre->id] == cd->pre) ? (*bm)[cd->pre->id] : nullptr;
            Block* postB = (cd->post && cd->post->id < g->blocks.n && g->blocks[cd->post->id] == cd->post) ? (*bm)[cd->post->id] : nullptr;
            if (preB || postB)
              f->callDeopts.push(IRFunc::CallDeopt{c, preB, postB});
          }
        }
      }
      im[i->id] = c;
      dst.push(c);
      if (callSp && (i->op == Op::Call || i->op == Op::CallInd) && !(c->aux & CALL_TAIL)) {
        bool hasOwnSp = false;
        Block* sb = i->bb;
        for (u32 k = 0; k < sb->insts.n; k++)
          if (sb->insts[k] == i) {
            for (u32 j = k + 1; j < sb->insts.n; j++) {
              Inst* nj = sb->insts[j];
              if (nj->dead || nj->op == Op::CallRes)
                continue;
              hasOwnSp = (nj->op == Op::Safepoint);
              break;
            }
            break;
          }
        if (!hasOwnSp) {
          Inst* nsp = make(f, nb, Op::Safepoint, IT_VOID, loc);
          nsp->imm = callSp->imm;
          for (Inst* ca : callSp->args)
            if (ca != call)
              addArg(nsp, ca);
          dst.push(nsp);
        }
      }
    };
    auto wireInlined = [&](Block*, Inst* i) {
      if (i->op == Op::Arg || i->op == Op::Ret)
        return;
      for (Inst* a : i->args)
        addArg(im[i->id], im[a->id]);
      if (i->op == Op::Safepoint && callSp) {
        Inst* dstSp = im[i->id];
        for (Inst* ca : callSp->args) {
          if (ca == call)
            continue;
          bool dup = false;
          for (Inst* ex : dstSp->args)
            if (ex == ca) {
              dup = true;
              break;
            }
          if (!dup)
            addArg(dstSp, ca);
        }
      }
    };

    // single-block fast path: splice directly into b at `at` (0 new blocks, 0 Br, no cfgEpoch++)
    Inst* singleRet = nullptr;
    if (g->blocks.n == 1) {
      Block* g0 = g->blocks[0];
      for (u32 k = g0->insts.n; k-- > 0;)
        if (!g0->insts[k]->dead) {
          if (g0->insts[k]->op == Op::Ret && g0->insts[k]->imm != RET_NEVER)
            singleRet = g0->insts[k];
          break;
        }
    }
    if (singleRet) {
      Block* g0 = g->blocks[0];
      Vec<Inst*>& spliced = inlSpliced;
      spliced.clear();
      spliced.reserve(g0->insts.n + (f->slots.n - slotBase));
      for (Inst* i : g0->insts) {
        if (i->dead || i->op == Op::Arg)
          continue;
        if (i == singleRet) {
          Loc loc = i->loc;
          loc.site = mapSite(loc.site);
          emitSlotEnds(f, b, spliced, slotBase, loc);
          continue;
        }
        cloneInlined(b, i, nullptr, spliced);
      }
      for (Inst* i : g0->insts)
        if (!i->dead)
          wireInlined(g0, i);
      u32 m = spliced.n, oldN = b->insts.n, tail = oldN - (at + 1);
      if (m == 0) {
        if (tail)
          memmove(b->insts.p + at, b->insts.p + at + 1, (size_t)tail * sizeof(Inst*));
        b->insts.n = oldN - 1;
      } else if (m == 1) {
        b->insts[at] = spliced[0];
      } else {
        b->insts.reserve(oldN - 1 + m);
        if (tail)
          memmove(b->insts.p + at + m, b->insts.p + at + 1, (size_t)tail * sizeof(Inst*));
        memcpy(b->insts.p + at, spliced.p, (size_t)m * sizeof(Inst*));
        b->insts.n = oldN - 1 + m;
      }
      finishCall([&](u32 k, u8) { return im[singleRet->args[k]->id]; }, true);
      return true;
    }

    // the instructions after the call continue in a new block; g->blocks[0] merges into b
    b->called = true;
    Block* cont = block(f, b);
    u32 tailN = b->insts.n - (at + 1);
    if (tailN)
      cont->insts.reserve(tailN);
    for (u32 k = at + 1; k < b->insts.n; k++) {
      b->insts[k]->bb = cont;
      cont->insts.push(b->insts[k]);
    }
    b->insts.resize(at);
    u32 want = at + g->blocks[0]->insts.n;
    if (b->insts.cap > 64 && b->insts.cap > want * 4) {
      Vec<Inst*> shrunk;
      shrunk.reserve(want);
      for (u32 k = 0; k < at; k++)
        shrunk.push(b->insts[k]);
      b->insts = std::move(shrunk);
    }
    for (Block* s : b->succs) {
      cont->succs.push(s);
      for (Block*& p : s->preds)
        if (p == b)
          p = cont;
    }
    b->succs.clear();

    // Interprocedural cold-exit promotion: redirect pure-reachable callee isDeopt exits
    // directly to the caller's pre-deopt block, and chain post-side-effect callee isDeopt
    // exits to the caller's post-deopt block instead of merging cold fallbacks into cont.
    const IRFunc::CallDeopt* cd = f->callDeoptEntry(call);
    Block* callerDeopt = cd ? cd->pre : nullptr;
    Block* callerPost = cd ? cd->post : nullptr;
    auto isAliveBlock = [&](Block* tgt) {
      if (!tgt)
        return false;
      for (Block* fb : f->blocks)
        if (fb == tgt)
          return true;
      return false;
    };
    if (callerDeopt && (!isAliveBlock(callerDeopt) || !callerDeopt->isDeopt || !callerDeopt->insts.n ||
                        callerDeopt->insts[0]->op == Op::Phi || callerDeopt->succs.n != 0))
      callerDeopt = nullptr;
    if (callerPost && (!isAliveBlock(callerPost) || !callerPost->isDeopt || !callerPost->insts.n ||
                       callerPost->insts[0]->op != Op::Phi || callerPost->insts[0]->ty != g->retTy ||
                       (callerPost->insts.n > 1 && callerPost->insts[1]->op == Op::Phi) ||
                       callerPost->succs.n != 0 || g->retTy != IT_W))
      callerPost = nullptr;
    Vec<u8> promoteDeopt;
    bool anyPromoted = false, anyPostChained = false;
    if (callerDeopt || callerPost) {
      bool anyCalleeDeopt = false;
      for (u32 k = 1; k < g->blocks.n; k++) {
        g->blocks[k]->id = k;
        if (g->blocks[k]->isDeopt)
          anyCalleeDeopt = true;
      }
      g->blocks[0]->id = 0;
      if (anyCalleeDeopt) {
        u32 gn = g->blocks.n;
        Vec<u8> hasSe, reach, afterSe;
        hasSe.assign(gn, 0);
        reach.assign(gn, 0);
        afterSe.assign(gn, 0);
        auto isLocalSlot = [](const Inst* p) {
          return p && (p->op == Op::Slot || (p->op == Op::Add && p->args.n == 2 && p->args[0]->op == Op::Slot && p->args[1]->op == Op::Const));
        };
        for (u32 k = 0; k < gn; k++) {
          for (Inst* i : g->blocks[k]->insts) {
            if (i->dead)
              continue;
            if (i->op == Op::Store) {
              if (!isLocalSlot(i->args[0])) {
                hasSe[k] = 1;
                break;
              }
            } else if (i->op == Op::Call) {
              IRFunc* cf = (u64)i->imm < M.funcs.n ? M.funcs[(u32)i->imm] : nullptr;
              if (!cf || (!cf->isConst && !cf->isPure)) {
                hasSe[k] = 1;
                break;
              }
            } else if (i->op == Op::VStore || i->op == Op::LoadTrap || i->op == Op::StoreTrap || isMemBarrier(i->op)) {
              hasSe[k] = 1;
              break;
            }
          }
        }
        Vec<u32> wl;
        reach[0] = 1;
        wl.push(0);
        for (u32 wi = 0; wi < wl.n; wi++) {
          Block* u = g->blocks[wl[wi]];
          if (u->isDeopt)
            continue;
          for (Block* s : u->succs)
            if (!reach[s->id]) {
              reach[s->id] = 1;
              wl.push(s->id);
            }
        }
        wl.clear();
        for (u32 k = 0; k < gn; k++)
          if (reach[k] && hasSe[k])
            for (Block* s : g->blocks[k]->succs)
              if (!afterSe[s->id]) {
                afterSe[s->id] = 1;
                wl.push(s->id);
              }
        for (u32 wi = 0; wi < wl.n; wi++)
          for (Block* s : g->blocks[wl[wi]]->succs)
            if (!afterSe[s->id]) {
              afterSe[s->id] = 1;
              wl.push(s->id);
            }
        u32 normalRets = 0;
        for (u32 k = 0; k < gn; k++) {
          Block* gb = g->blocks[k];
          Inst* tr = gb->term();
          if (!gb->isDeopt && tr && tr->op == Op::Ret && tr->imm != RET_NEVER)
            normalRets++;
        }
        promoteDeopt.assign(gn, 0);
        for (u32 k = 1; k < gn; k++) {
          Block* gb = g->blocks[k];
          if (!reach[k] || !gb->isDeopt || gb->succs.n != 0 || !gb->insts.n)
            continue;
          if (callerDeopt && !afterSe[k] && gb->insts[0]->op != Op::Phi) {
            promoteDeopt[k] = 1;
            anyPromoted = true;
          } else if (callerPost && normalRets > 0) {
            Inst* tr = gb->term();
            if (tr && tr->op == Op::Ret && tr->imm != RET_NEVER && tr->args.n == 1 && tr->args[0]->ty == IT_W) {
              promoteDeopt[k] = 2;
              anyPostChained = true;
            }
          }
        }
      }
    }

    Vec<Block*>& bm = inlBm;
    bm.clear();
    g->blocks[0]->id = 0;
    bm.push(b);
    for (u32 k = 1; k < g->blocks.n; k++) {
      g->blocks[k]->id = k;
      if (anyPromoted && promoteDeopt[k] == 1) {
        bm.push(callerDeopt);
      } else {
        Block* nb = block(f, b);
        nb->rare |= g->blocks[k]->rare;
        bm.push(nb);
      }
    }
    Vec<Block*> keepBlocks;
    if (anyPromoted) {
      keepBlocks.reserve(g->blocks.n);
      for (u32 k = 0; k < g->blocks.n; k++)
        if (promoteDeopt[k] != 1)
          keepBlocks.push(g->blocks[k]);
        else
          for (Inst* gi : g->blocks[k]->insts)
            im[gi->id] = nullptr;
    }
    Vec<Pair<Block*, Inst*>>& rets = inlRets;
    rets.clear();
    Vec<Pair<Block*, Inst*>> postRets;
    cloneRegion(
        f, anyPromoted ? keepBlocks : g->blocks, bm, im,
        [&](Block* nb, Inst* i) {
          if (i->op == Op::Arg)
            return true;
          if (i->op == Op::Ret && i->imm != RET_NEVER) {
            Loc loc = i->loc;
            loc.site = mapSite(loc.site);
            emitSlotEnds(f, nb, nb->insts, slotBase, loc);
            if (anyPostChained && i->bb->id < promoteDeopt.n && promoteDeopt[i->bb->id] == 2) {
              Inst* j = make(f, nb, Op::Br, IT_VOID, loc);
              j->tgt[0] = callerPost;
              nb->insts.push(j);
              postRets.push(makePair(nb, i));
              return true;
            }
            Inst* j = make(f, nb, Op::Br, IT_VOID, loc);
            j->tgt[0] = cont;
            nb->insts.push(j);
            rets.push(makePair(nb, i));
            return true;
          }
          cloneInlined(nb, i, &bm, nb->insts);
          return true;
        },
        [](Block*) { return true; }, wireInlined);
    if (anyPromoted) {
      for (u32 k = 1; k < g->blocks.n; k++)
        if (promoteDeopt[k] == 1)
          for (Block* p : g->blocks[k]->preds)
            if (promoteDeopt[p->id] != 1)
              callerDeopt->preds.push(bm[p->id]);
    }
    if (anyPostChained) {
      Inst* postPhi = callerPost->insts[0];
      for (auto& pr : postRets) {
        pr.first->succs.push(callerPost);
        callerPost->preds.push(pr.first);
        addArg(postPhi, im[pr.second->args[0]->id]);
      }
    }
    for (auto& r : rets) {
      r.first->succs.push(cont);
      cont->preds.push(r.first);
    }

    // the call's value and further result pieces (CallRes): the returned
    // ones, phis of several
    u32 nphi = 0;
    auto result = [&](u32 k, u8 ty) {
      if (rets.n == 1)
        return im[rets[0].second->args[k]->id];
      Inst* p = make(f, cont, Op::Phi, ty, call->loc);
      for (auto& r : rets)
        addArg(p, im[r.second->args[k]->id]);
      cont->insts.insert(nphi++, p);
      return p;
    };
    finishCall(result, rets.n != 0);

    // append the remaining cloned blocks and continuation directly to avoid O(K * nb) rebuilds
    for (u32 k = 1; k < bm.n; k++) {
      if (anyPromoted && promoteDeopt[k] == 1)
        continue;
      bm[k]->id = f->blocks.n;
      f->blocks.push(bm[k]);
    }
    if (g->hasTraps)
      f->hasTraps = true;
    cont->id = f->blocks.n;
    f->blocks.push(cont);
    f->cfgEpoch++;
    if (!rets.n) {
      markReachable(f);
      return false;
    }
    return true;
  }

  // iterative Tarjan SCC over a graph of n nodes with out-degree deg(v) and
  // target edge(v, e); calls onScc(members, selfLoop) in topological order
  template <class Deg, class Edge, class OnScc>
  static void tarjanSCC(u32 n, Deg deg, Edge edge, OnScc onScc) {
    Vec<u32> index, low, stack, members;
    Vec<u8> on, self;
    index.resize(n);
    low.resize(n);
    on.resize(n);
    self.resize(n);
    index.fill(UINT32_MAX);
    u32 next = 0;
    Vec<Pair<u32, u32>> work;
    for (u32 r = 0; r < n; r++) {
      if (index[r] != UINT32_MAX)
        continue;
      work.push(makePair(r, 0u));
      while (work.n) {
        u32 v = work.back().first;
        u32& e = work.back().second;
        if (e == 0 && index[v] == UINT32_MAX) {
          index[v] = low[v] = next++;
          stack.push(v);
          on[v] = 1;
        }
        if (e < deg(v)) {
          u32 w = edge(v, e++);
          if (w == v)
            self[v] = 1;
          if (index[w] == UINT32_MAX)
            work.push(makePair(w, 0u));
          else if (on[w] && index[w] < low[v])
            low[v] = index[w];
          continue;
        }
        work.pop();
        if (work.n) {
          u32 p = work.back().first;
          if (low[v] < low[p])
            low[p] = low[v];
        }
        if (low[v] != index[v])
          continue;
        members.clear();
        u32 w;
        do {
          w = stack.back();
          stack.pop();
          on[w] = 0;
          members.push(w);
        } while (w != v);
        onScc(members, members.n == 1 && self[v]);
      }
    }
  }

  // by block of f (ids renumbered): on a cycle of the CFG, a strongly
  // connected component (Tarjan) of several blocks or a self loop
  RIVR_NOINLINE void cyclic(IRFunc* f, Vec<u8>& in) {
    u32 n = f->blocks.n;
    for (u32 k = 0; k < n; k++)
      f->blocks[k]->id = k;
    in.assign(n, 0);
    tarjanSCC(
        n,
        [&](u32 v) { return f->blocks[v]->succs.n; },
        [&](u32 v, u32 e) { return f->blocks[v]->succs[e]->id; },
        [&](const Vec<u32>& ms, bool self) {
          if (ms.n > 1 || self)
            for (u32 w : ms)
              in[w] = 1;
        });
  }
  RIVR_NOINLINE bool hasLoop(IRFunc* g) {
    Vec<u8> in;
    cyclic(g, in);
    for (u8 v : in)
      if (v)
        return true;
    return false;
  }

  // Inlining leaves only loads and stores at the address p: `visit` sees
  // its function's accesses and calls at fixed offsets of p.
  template <class C, class V>
  bool localAfterInline(Inst* p, C&& inlines, V&& visit, bool fixed = true, u32 depth = 0) {
    for (Inst* u : p->users) {
      if (u->dead || u->op == Op::DbgValue)
        continue;
      if (u->op == Op::Add) {
        if (!localAfterInline(u, inlines, visit, fixed && u->args[1]->op == Op::Const, depth))
          return false;
        continue;
      }
      if (u->op == Op::Call && depth < PTR_DEPTH && inlines(M.funcs[(u32)u->imm])) {
        for (Inst* a : M.funcs[(u32)u->imm]->blocks[0]->insts)
          if (!a->dead && a->op == Op::Arg && (u64)a->imm < u->args.n && u->args[(u32)a->imm] == p &&
              !localAfterInline(a, inlines, visit, fixed, depth + 1))
            return false;
      } else if (u->vol || !(u->op == Op::Load || (u->op == Op::Store && u->args[1] != p) ||
                             (((u->op == Op::MemSet && u->args[1] != p) || u->op == Op::MemCopy) && u->args[2]->op == Op::Const)))
        return false;
      if (!depth && fixed)
        visit(u);
    }
    return true;
  }

  // strongly connected components of the call graph, callees first (Tarjan)
  RIVR_NOINLINE void components(Vec<u32>& comp, Vec<Vec<u32>>& sccs) {
    u32 n = M.funcs.n;
    Vec<Vec<u32>> calls;
    calls.resize(n);
    for (IRFunc* f : M.funcs)
      for (Block* b : f->blocks)
        for (Inst* i : b->insts)
          if (!i->dead && i->op == Op::Call)
            calls[f->index].push((u32)i->imm);
    comp.resize(n);
    tarjanSCC(
        n,
        [&](u32 v) { return calls[v].n; },
        [&](u32 v, u32 e) { return calls[v][e]; },
        [&](const Vec<u32>& ms, bool) {
          Vec<u32>& c = sccs.add();
          for (u32 w : ms) {
            comp[w] = sccs.n - 1;
            c.push(w);
          }
        });
  }

  static bool leaf(IRFunc* g) {
    for (Block* b : g->blocks) {
      if (coldTrap(b))
        continue;
      for (Inst* i : b->insts)
        if (!i->dead && (i->op == Op::Call || i->op == Op::CallInd))
          return false;
    }
    return true;
  }

  // Keep the original ABI, replacing bound parameters only inside the clone.
  RIVR_NOINLINE IRFunc* cloneFunc(IRFunc* g, const Vec<Binding>& spec, u32 id) {
    IRFunc* nf = M.A.make<IRFunc>();
    nf->name = strtab.internf("%s$s%u", strtab.str(g->name), id);
    nf->loc = g->loc;
    nf->index = M.funcs.n;
    nf->nparams = g->nparams;
    nf->retVal = g->retVal;
    nf->retTy = g->retTy;
    for (u8 t : g->paramTy)
      nf->paramTy.push(t);
    copyCallSig(nf->abi, g->abi);
    for (DbgVar v : g->dbgVars)
      nf->dbgVars.push(v);
    nf->dbgRet = g->dbgRet;
    for (Slot& s : g->slots)
      nf->slots.push(s);
    for (InlineSite s : g->sites)
      nf->sites.push(s);
    nf->inlineHint = g->inlineHint;
    nf->softInline = g->softInline;
    nf->alwaysInline = g->alwaysInline;
    nf->exported = false;
    nf->sret = g->sret;
    nf->cConv = g->cConv;
    M.funcs.push(nf);

    auto binding = [&](Inst* arg) -> const Binding* {
      if (arg->op == Op::Arg)
        for (const Binding& b : spec)
          if (b.param == (u32)arg->imm)
            return &b;
      return nullptr;
    };

    Vec<Block*> bm;
    for (u32 k = 0; k < g->blocks.n; k++) {
      g->blocks[k]->id = k;
      Block* nb = block(nf, nullptr);
      nb->rare = g->blocks[k]->rare;
      nb->id = k;
      bm.push(nb);
      nf->blocks.push(nb);
    }
    Vec<Inst*> im;
    im.resize(g->nextId);
    cloneRegion(
        nf, g->blocks, bm, im,
        [&](Block* nb, Inst* i) {
          const Binding* bound = binding(i->op == Op::CallInd && i->args.n ? i->args[0] : i);
          Inst* c = nullptr;
          if (i->op == Op::Arg && bound) {
            c = make(nf, nb, bound->op, i->ty, i->loc);
            c->imm = bound->value;
          } else if (i->op == Op::CallInd && bound && bound->op == Op::Func &&
                     (u32)bound->value < M.funcs.n && (u32)i->imm < M.sigs.n &&
                     sameCallSig(M.funcs[(u32)bound->value]->abi, M.sigs[(u32)i->imm])) {
            c = make(nf, nb, Op::Call, i->ty, i->loc);
            c->size = i->size;
            c->sign = i->sign;
            c->vol = i->vol;
            c->aux = i->aux;
            c->imm = bound->value;
          } else {
            c = irCloneInst(nf, i, nb, &bm);
            if (i->op == Op::Call && (u32)i->imm == g->index) {
              bool same = true;
              for (auto& kv : spec)
                same &= kv.param < i->args.n && i->args[kv.param]->op == Op::Arg && (u32)i->args[kv.param]->imm == kv.param;
              if (same)
                c->imm = nf->index;
            }
          }
          im[i->id] = c;
          nb->insts.push(c);
          return true;
        },
        [](Block*) { return true; },
        [&](Block*, Inst* i) {
          Inst* c = im[i->id];
          u32 start = i->op == Op::CallInd && c->op == Op::Call ? 1u : 0u;
          for (u32 k = start; k < i->args.n; k++)
            addArg(c, im[i->args[k]->id]);
        });
    irCleanup(nf);
    return nf;
  }

  // Look through ABI normalization of integer and boolean branch arguments.
  static u64 paramBit(Inst* i) {
    while (i->op == Op::SExt || i->op == Op::ZExt || i->op == Op::Ext64 || i->op == Op::Trunc64)
      i = i->args[0];
    return i->op == Op::Arg && (u64)i->imm < 64 ? 1ull << i->imm : 0;
  }

  static u64 branchParam(Inst* i) {
    Inst* cond = i->args[0];
    if (isCmp(cond->op)) {
      if (cond->args[1]->op == Op::Const)
        cond = cond->args[0];
      else if (cond->args[0]->op == Op::Const)
        cond = cond->args[1];
    }
    return paramBit(cond);
  }

  RIVR_NOINLINE void specializeCalls() {
    if (M.size || M.level < 2)
      return;
    u32 origN = M.funcs.n;
    struct Candidate {
      u64 calls, branches, forwarded, repeated;
      u32 cost, spent, made;
    };
    Vec<Candidate> candidates;
    candidates.resize(origN);
    for (u32 gi = 0; gi < origN; gi++) {
      IRFunc* g = M.funcs[gi];
      u32 gc = cost(M, g);
      if (gc <= SMALL || gc > SPEC_MAX)
        continue;
      if (g->noinline || hasOwnFrame(g))
        continue;
      u64 mask = 0, branches = 0, forwarded = 0, repeated = 0;
      for (Block* b : g->blocks)
        for (Inst* i : b->insts) {
          if (i->dead)
            continue;
          if (i->op == Op::CallInd && i->args.n && i->args[0]->op == Op::Arg && (u64)i->args[0]->imm < 64)
            mask |= 1ull << (u32)i->args[0]->imm;
          if (i->op == Op::CondBr || i->op == Op::Switch) {
            u64 bit = branchParam(i);
            repeated |= branches & bit;
            branches |= bit;
          }
          if (i->op == Op::Call && M.funcs[(u32)i->imm]->inlineHint)
            for (Inst* a : i->args)
              forwarded |= paramBit(a);
        }
      candidates[gi] = {mask, branches, forwarded, repeated, gc, 0, 0};
    }
    // by callee: the bindings asked for, with their clone or none where it does not pay
    Vec<Vec<SpecEntry>> clones;
    clones.resize(origN);
    Vec<Binding> spec, other;
    // the parameters of call that a clone of its callee binds: function addresses for its
    // indirect calls, else constants for its branches (the result: their parameters)
    auto bind = [&](Inst* call, const Candidate& c, Vec<Binding>& out) {
      out.clear();
      u64 constants = 0;
      for (u32 k = 0; k < call->args.n && k < 64; k++) {
        Inst* a = call->args[k];
        if (c.calls) {
          if ((c.calls >> k & 1) && a->op == Op::Func && (u64)a->imm < origN)
            out.push(Binding{k, a->op, a->imm});
        } else if ((c.branches >> k & 1) && a->op == Op::Const) {
          constants |= 1ull << k;
          out.push(Binding{k, a->op, a->imm});
        }
      }
      return constants;
    };
    auto sameSpec = [](const Vec<Binding>& x, const Vec<Binding>& y) {
      bool eq = x.n == y.n;
      for (u32 j = 0; eq && j < x.n; j++)
        eq = x[j] == y[j];
      return eq;
    };
    Vec<Vec<Pair<u32, Inst*>>> sites;
    sites.resize(origN);
    for (u32 fi = 0; fi < origN; fi++)
      for (Block* b : M.funcs[fi]->blocks)
        for (Inst* i : b->insts)
          if (!i->dead && i->op == Op::Call && (u64)i->imm < origN && (candidates[(u32)i->imm].calls || candidates[(u32)i->imm].branches))
            sites[(u32)i->imm].push(makePair(fi, i));
    // a block's frequency per run of its function
    Vec<Vec<double>> freqs;
    auto freqOf = [&](IRFunc* x, Block* b) {
      if (freqs.n <= x->index)
        freqs.resize(x->index + 1);
      if (!freqs[x->index].n)
        timeOf(M, x, freqs[x->index]);
      return freqs[x->index][b->id];
    };
    // A constant passed to an inline function can decide several branches there.
    // Count one level only, at least the usual credit for a forwarded argument.
    Vec<Vec<double>> inlineTests;
    auto forwarded = [&](IRFunc* h, u32 arg) {
      if (h->weak || h->softInline || h->noinline || hasOwnFrame(h) || !h->blocks.n || arg >= h->nparams || arg >= 64)
        return 1.;
      if (inlineTests.n <= h->index)
        inlineTests.resize(h->index + 1);
      Vec<double>& tests = inlineTests[h->index];
      if (!tests.n) {
        tests.assign(h->nparams, 0);
        for (Block* b : h->blocks) {
          Inst* t = b->term();
          if (t && (t->op == Op::CondBr || t->op == Op::Switch))
            if (u64 bit = branchParam(t)) {
              u32 p = (u32)__builtin_ctzll(bit);
              if (p < tests.n)
                tests[p] += freqOf(h, b);
            }
        }
      }
      return std::max(1., tests[arg]);
    };
    // what a clone of g with these parameters bound decides per run: indirect calls (a call
    // sequence each), branches and the arguments of calls to inline
    auto decided = [&](IRFunc* g, const Vec<Binding>& bound) {
      u64 mask = 0;
      for (const Binding& x : bound)
        mask |= 1ull << x.param;
      double n = 0;
      for (Block* b : g->blocks)
        for (Inst* i : b->insts) {
          if (i->dead)
            continue;
          double k = 0;
          if (i->op == Op::CallInd && i->args.n && (paramBit(i->args[0]) & mask))
            k = SIZE_SMALL;
          else if (i->op == Op::CondBr || i->op == Op::Switch)
            k = (branchParam(i) & mask) != 0;
          else if (i->op == Op::Call && M.funcs[(u32)i->imm]->inlineHint)
            for (u32 j = 0; j < i->args.n; j++)
              if (paramBit(i->args[j]) & mask)
                k += forwarded(M.funcs[(u32)i->imm], j);
          if (k)
            n += k * freqOf(g, b);
        }
      return n;
    };
    Vec<u32> origins;
    Vec<Pair<Inst*, u32>> redirects;
    // Visit new clones with the same budgets. Keep the originals available
    // until all callers have supplied their own combinations of constants.
    for (u32 fi = 0; fi < M.funcs.n; fi++) {
      IRFunc* f = M.funcs[fi];
      if (fi >= origN) {
        bool nested = false;
        for (Block* b : f->blocks)
          for (Inst* i : b->insts)
            if (!i->dead && i->op == Op::Call && (u64)i->imm < origN && (u32)i->imm != origins[fi - origN])
              nested |= candidates[(u32)i->imm].branches || candidates[(u32)i->imm].calls;
        if (nested || leaf(f)) {
          Opt opt(M, f);
          opt.simplify();
          opt.foldBranches();
          irCleanup(f);
        }
        if (!nested)
          continue;
      }
      for (Block* b : f->blocks) {
        if (b->term() && b->term()->op == Op::Ret && b->term()->imm == RET_NEVER)
          continue;
        for (Inst* call : b->insts) {
          if (call->dead || call->op != Op::Call)
            continue;
          u32 gi = (u32)call->imm;
          if (gi >= origN || (fi >= origN && gi == origins[fi - origN]))
            continue;
          Candidate& candidate = candidates[gi];
          if (!candidate.calls && !candidate.branches)
            continue;
          u64 constants = bind(call, candidate, spec);
          if (!spec.n)
            continue;
          SpecEntry* known = nullptr;
          for (SpecEntry& e : clones[gi])
            if (sameSpec(e.spec, spec))
              known = &e;
          if (known && !known->fn)
            continue;
          IRFunc* nf = known ? known->fn : nullptr;
          if (!nf) {
            if (candidate.made >= SPEC_CLONES)
              continue;
            u32 size = candidate.cost;
            if (constants) {
              // Charge only reachable blocks. Repeated mode tests can simplify several paths.
              u32 full = candidate.cost;
              size = callCost(M.funcs[gi], call, full, constants);
              if (size <= SMALL || size + candidate.spent > SPEC_MAX)
                continue;
              u32 saving = constants & candidate.repeated ? SIZE_SMALL : full / 3;
              if (!(constants & candidate.forwarded) && full - size < saving)
                continue;
            }
            SpecEntry& e = clones[gi].add();
            for (auto& kv : spec)
              e.spec.push(kv);
            // the clone's sites: in the original functions and in the clone visited
            double runs = 0;
            auto add = [&](IRFunc* x, Inst* site) {
              bind(site, candidate, other);
              if (sameSpec(other, spec))
                runs += freqOf(x, site->bb);
            };
            for (auto& site : sites[gi])
              add(M.funcs[site.first], site.second);
            if (fi >= origN)
              for (Block* sb : f->blocks)
                for (Inst* s : sb->insts)
                  if (!s->dead && s->op == Op::Call && (u32)s->imm == gi)
                    add(f, s);
            if (!copyPays(runs * decided(M.funcs[gi], spec), size))
              continue;
            if (constants)
              candidate.spent += size;
            nf = cloneFunc(M.funcs[gi], spec, candidate.made++);
            origins.push(gi);
            e.fn = nf;
          }
          redirects.push(makePair(call, nf->index));
        }
      }
    }
    for (auto& r : redirects)
      r.first->imm = r.second;
  }

  // the calling convention for these values; false where one is not a single piece
  RIVR_NOINLINE bool plainSig(const Vec<Inst*>& params, u8 retTy, AbiSig& sig) {
    Vec<AbiArg> ps;
    for (Inst* p : params)
      if (isVecTy(p->ty))
        return false;
      else
        ps.add().ty = p->ty;
    if (isVecTy(retTy))
      return false;
    AbiArg r;
    r.ty = retTy;
    abiSignature(M, ps, r, sig);
    bool ret = retTy != IT_VOID;
    bool ok = !sig.sret && !sig.pop && sig.ret.pieces.n == ret && (!ret || sig.ret.pieces[0].ty == retTy) && sig.params.n == params.n;
    for (u32 k = 0; k < params.n && ok; k++)
      ok = sig.params[k].pieces.n == 1 && sig.params[k].pieces[0].ty == params[k]->ty;
    return ok;
  }

  // a cold function of blocks of g (the first is the entry) with params and
  // consts from outside them
  RIVR_NOINLINE IRFunc* outline(IRFunc* g, const Vec<Block*>& blocks, const Vec<Inst*>& params, const Vec<Inst*>& consts,
                                bool retVal, AbiSig& sig, Vec<u8>& coldFn) {
    IRFunc* cold = M.A.make<IRFunc>();
    cold->index = M.funcs.n;
    cold->nparams = params.n;
    cold->retVal = retVal;
    cold->retTy = retVal ? g->retTy : (u8)IT_VOID;
    cold->cold = true;
    for (Inst* p : params)
      cold->paramTy.push(p->ty);
    copyAbiMeta(cold->abi, sig.locs, sig.rets, sig.locFirst, sig.argStack, sig.pop);
    if (retVal)
      cold->abi.retTy.push(g->retTy);
    for (InlineSite s : g->sites)
      cold->sites.push(s);
    M.funcs.push(cold);
    if (coldFn.n <= cold->index)
      coldFn.resize(cold->index + 1);
    coldFn[cold->index] = 1;

    for (u32 k = 0; k < g->blocks.n; k++)
      g->blocks[k]->id = k;
    Vec<Block*> bm;
    bm.resize(g->blocks.n);
    for (u32 k = 0; k < blocks.n; k++) {
      Block* nb = block(cold, nullptr);
      nb->rare = blocks[k]->rare;
      nb->id = k;
      bm[blocks[k]->id] = nb;
      cold->blocks.push(nb);
    }
    Vec<Inst*> im;
    im.resize(g->nextId);
    Block* entry = cold->blocks[0];
    auto start = [&](Inst* i, Op op) {
      Inst* c = im[i->id] = make(cold, entry, op, i->ty, i->loc);
      entry->insts.push(c);
      return c;
    };
    for (u32 k = 0; k < params.n; k++)
      start(params[k], Op::Arg)->imm = k;
    for (Inst* i : consts) {
      Inst* c = start(i, i->op);
      c->imm = i->imm;
      c->aux = i->aux;
    }
    cloneRegion(
        cold, blocks, bm, im,
        [](Block*, Inst*) { return false; },
        [&](Block* p) { return bm[p->id] != nullptr; },
        [&](Block* sb, Inst* i) {
          Inst* c = im[i->id];
          if (i->op == Op::DbgValue)
            for (Inst* a : i->args)
              if (!im[a->id])
                return;
          for (u32 k = 0; k < i->args.n; k++)
            if (i->op != Op::Phi || bm[sb->preds[k]->id])
              addArg(c, im[i->args[k]->id]);
        });
    return cold;
  }

  // outlines the slow path of non-recursive functions with a small single-block
  // early return so the fast path can inline into callers
  RIVR_NOINLINE void splitEarlyReturn(Vec<u8>& coldFn) {
    if (M.size || M.level < 2)
      return;
    u32 origN = M.funcs.n;
    Vec<u32> comp;
    Vec<Vec<u32>> sccs;
    components(comp, sccs);
    Vec<u8> rec, isLeaf, inlineable, inLoop;
    rec.assign(origN, 0);
    isLeaf.resize(origN);
    inlineable.assign(origN, 0);
    Vec<u32> internalCalls, gCost;
    internalCalls.assign(origN, 0);
    gCost.resize(origN);
    for (u32 gi = 0; gi < origN; gi++) {
      IRFunc* g = M.funcs[gi];
      isLeaf[gi] = leaf(g);
      gCost[gi] = cost(M, g);
      if (sccs[comp[gi]].n > 1)
        rec[gi] = 1;
    }
    for (u32 gi = 0; gi < origN; gi++) {
      IRFunc* f = M.funcs[gi];
      bool cyclicValid = false;
      for (Block* b : f->blocks)
        for (Inst* i : b->insts)
          if (!i->dead && i->op == Op::Call) {
            u32 t = (u32)i->imm;
            if (t == gi)
              rec[gi] = 1;
            else if (t < origN) {
              internalCalls[t]++;
              if (!inlineable[t] && gCost[t] > SMALL) {
                u32 lim = SMALL;
                if (isLeaf[t]) {
                  if (M.level >= 3) {
                    lim = 2 * SMALL;
                  } else if (gCost[t] <= SITE_MAX) {
                    if (!cyclicValid) {
                      cyclic(f, inLoop);
                      cyclicValid = true;
                    }
                    if (inLoop[b->id])
                      lim = 2 * SMALL;
                  }
                }
                if (callCost(M.funcs[t], i, gCost[t]) <= lim)
                  inlineable[t] = 1;
              }
            }
          }
    }
    for (u32 gi = 0; gi < origN; gi++) {
      IRFunc* g = M.funcs[gi];
      if (rec[gi] || !internalCalls[gi] || inlineable[gi] || g->inlineHint || g->noinline || (M.hasMain && gi == M.mainIdx) ||
          g->sret || g->abi.pop || g->abi.retTy.n > 1 || g->blocks.n < 3 || gCost[gi] <= SMALL || hasOwnFrame(g))
        continue;
      Block* b0 = g->blocks[0];
      if (b0->preds.n != 0)
        continue;
      Inst* term = b0->term();
      if (!term || term->op != Op::CondBr || term->tgt[0] == term->tgt[1] || term->tgt[0] == b0 || term->tgt[1] == b0)
        continue;
      u32 b0Cost = instCost(M, term);
      bool b0Ok = true;
      for (Inst* i : b0->insts) {
        if (i->dead || i == term)
          continue;
        if (i->op != Op::DbgValue && (!isPure(i) || i->op == Op::Slot || i->op == Op::Phi)) {
          b0Ok = false;
          break;
        }
        b0Cost += instCost(M, i);
      }
      if (!b0Ok || b0Cost > 12)
        continue;
      auto isFastArm = [&](Block* fb) {
        if (fb->preds.n != 1 || fb->preds[0] != b0 || fb->succs.n != 0)
          return false;
        Inst* ft = fb->term();
        if (!ft || ft->op != Op::Ret || ft->imm == RET_NEVER)
          return false;
        u32 fc = 0;
        for (Inst* i : fb->insts) {
          if (i->dead)
            continue;
          if (i != ft && (isMemBarrier(i->op) || i->op == Op::Slot || i->op == Op::SlotEnd || i->op == Op::Phi ||
                          i->op == Op::Bsp))
            return false;
          fc += instCost(M, i);
        }
        return b0Cost + fc <= 12;
      };
      i32 fastArm = -1;
      for (u32 arm = 0; arm < 2; arm++)
        if (isFastArm(term->tgt[arm]) && term->tgt[1 - arm]->preds.n == 1 && term->tgt[1 - arm]->preds[0] == b0) {
          fastArm = (i32)arm;
          break;
        }
      if (fastArm < 0)
        continue;
      Block *fast = term->tgt[fastArm], *slow = term->tgt[1 - fastArm];
      bool slowPhi = false;
      for (Inst* i : slow->insts)
        slowPhi |= !i->dead && i->op == Op::Phi;
      if (slowPhi)
        continue;
      for (u32 k = 0; k < g->blocks.n; k++)
        g->blocks[k]->id = k;
      Vec<u8> inSlow;
      inSlow.resize(g->blocks.n);
      Vec<Block*> slowBlocks;
      inSlow[slow->id] = 1;
      slowBlocks.push(slow);
      bool badCfg = false;
      for (u32 wi = 0; wi < slowBlocks.n; wi++)
        for (Block* s : slowBlocks[wi]->succs) {
          if (s == b0 || s == fast) {
            badCfg = true;
            break;
          }
          if (!inSlow[s->id]) {
            inSlow[s->id] = 1;
            slowBlocks.push(s);
          }
        }
      if (badCfg)
        continue;
      Vec<Inst*> origArgs;
      origArgs.resize(g->nparams);
      Vec<Inst*> b0Consts, extraLive;
      bool badTy = false;
      for (Inst* i : b0->insts) {
        if (i->dead || i == term || i->op == Op::DbgValue)
          continue;
        if (i->op == Op::Arg && (u64)i->imm < g->nparams) {
          origArgs[(u32)i->imm] = i;
          continue;
        }
        bool liveInSlow = false;
        for (Inst* u : i->users)
          if (!u->dead && u->op != Op::DbgValue && inSlow[u->bb->id]) {
            liveInSlow = true;
            break;
          }
        if (!liveInSlow)
          continue;
        if (i->op == Op::Const || i->op == Op::Global || i->op == Op::Func)
          b0Consts.push(i);
        else {
          if (isVecTy(i->ty)) {
            badTy = true;
            break;
          }
          extraLive.push(i);
        }
      }
      if (badTy)
        continue;
      Vec<Inst*> coldParams;
      for (u32 k = 0; k < origArgs.n; k++)
        if (origArgs[k]) {
          if (isVecTy(origArgs[k]->ty)) {
            badTy = true;
            break;
          }
          coldParams.push(origArgs[k]);
        }
      if (badTy)
        continue;
      for (Inst* v : extraLive)
        coldParams.push(v);
      AbiSig sig;
      if (!plainSig(coldParams, g->retVal ? g->retTy : (u8)IT_VOID, sig))
        continue;

      IRFunc* cold = outline(g, slowBlocks, coldParams, b0Consts, g->retVal, sig, coldFn);
      cold->name = strtab.internf("%s.cold", strtab.str(g->name));
      cold->loc = g->loc;
      cold->dbgRet = g->dbgRet;
      for (Slot& s : g->slots)
        cold->slots.push(s);
      g->slots.clear();
      for (DbgVar& v : g->dbgVars) {
        cold->dbgVars.push(v);
        if (v.slot >= 0)
          v.slot = -1;
      }
      irCleanup(cold);

      Block* callBlk = block(g, b0);
      Loc cloc = slow->insts.n ? slow->insts[0]->loc : term->loc;
      Inst* call = make(g, callBlk, Op::Call, g->retVal ? g->retTy : (u8)IT_VOID, cloc);
      call->imm = cold->index;
      for (Inst* p : coldParams)
        addArg(call, p);
      callBlk->insts.push(call);
      Inst* ret = make(g, callBlk, Op::Ret, IT_VOID, cloc);
      if (g->retVal)
        addArg(ret, call);
      callBlk->insts.push(ret);
      callBlk->preds.push(b0);
      term->tgt[1 - fastArm] = callBlk;
      for (Block*& s : b0->succs)
        if (s == slow)
          s = callBlk;
      for (Block* b : g->blocks)
        if (b != b0 && b != fast)
          for (Inst* i : b->insts) {
            dropArgs(i);
            i->dead = true;
          }
      g->blocks.clear();
      b0->id = 0;
      fast->id = 1;
      callBlk->id = 2;
      g->blocks.push(b0);
      g->blocks.push(fast);
      g->blocks.push(callBlk);
      g->cfgEpoch++;
      irEpoch++;
      irCleanup(g);
    }
  }

  // Outlines single-block cold tails (throw/abort paths or PGO/hinted <= 5%
  // unlikely exits) into cold=true noinline helpers so hot functions pack tightly.
  RIVR_NOINLINE void outlineColdBlocks(Vec<u8>& coldFn) {
    if (M.size || M.level < 2)
      return;
    u32 origN = M.funcs.n;
    u32 outIdx = 0;
    for (u32 fi = 0; fi < origN; fi++) {
      IRFunc* f = M.funcs[fi];
      if (!f->blocks.n || f->blocks.n < 3 || f->cold || f->hasEh || f->hasAlloca || f->variadic || f->sret ||
          f->abi.pop || f->abi.retTy.n > 1 || hasOwnFrame(f))
        continue;
      bool hasPgo = M.hasPgo && f->pgoCounts.n == f->blocks.n && f->pgoEntry >= 64;
      for (u32 bi = 1; bi < f->blocks.n; bi++) {
        Block* b = f->blocks[bi];
        if (b->succs.n != 0 || b->preds.n != 1)
          continue;
        Inst* term = b->term();
        if (!term || term->op != Op::Ret)
          continue;
        bool isCold = coldTrap(b);
        if (!isCold && hasPgo && f->pgoCounts[bi] == 0)
          isCold = true;
        if (!isCold) {
          Block* p = b->preds[0];
          Inst* pt = p->term();
          if (pt && pt->op == Op::CondBr && pt->aux && pt->tgt[0] != pt->tgt[1]) {
            u32 prob = pt->tgt[0] == b ? (pt->aux - 1) : (1000 - (pt->aux - 1));
            if (prob <= 50)
              isCold = true;
          }
        }
        if (!isCold)
          continue;
        u32 bc = 0;
        bool ok = true;
        Vec<Inst*> liveIn, localConsts;
        Vec<u8> seenIn;
        seenIn.assign(f->nextId, 0);
        for (Inst* i : b->insts) {
          if (i->dead || i->op == Op::DbgValue)
            continue;
          if (i->op == Op::Phi || i->op == Op::Slot || i->op == Op::SlotEnd || i->op == Op::Asm ||
              i->op == Op::BuildError || i->op == Op::CallRes || i->op == Op::Sp || i->op == Op::Pc ||
              i->op == Op::Bsp || i->op == Op::Fp || i->op == Op::RetAddr || isStackOp(i->op) || isVaArea(i->op) ||
              (i->op == Op::Call && std::string_view(S(M.funcs[(u32)i->imm]->name)) == "__rv_throw")) {
            ok = false;
            break;
          }
          bc += instCost(M, i);
          for (Inst* a : i->args) {
            if (a->bb == b)
              continue;
            if (a->op == Op::Slot || isVecTy(a->ty)) {
              ok = false;
              break;
            }
            if (a->op == Op::Const || a->op == Op::Global || a->op == Op::Func) {
              if (!seenIn[a->id]) {
                seenIn[a->id] = 1;
                localConsts.push(a);
              }
              continue;
            }
            if (!seenIn[a->id]) {
              seenIn[a->id] = 1;
              liveIn.push(a);
            }
          }
          if (!ok || liveIn.n > 4) {
            ok = false;
            break;
          }
        }
        if (!ok || bc < 10)
          continue;
        AbiSig sig;
        if (!plainSig(liveIn, term->args.n ? f->retTy : (u8)IT_VOID, sig))
          continue;
        Vec<Block*> blocks;
        blocks.push(b);
        IRFunc* cold = outline(f, blocks, liveIn, localConsts, term->args.n != 0, sig, coldFn);
        for (DbgVar v : f->dbgVars) {
          v.slot = -1;
          cold->dbgVars.push(v);
        }
        StrBuf nm;
        nm.put("__cold_").put(S(f->name)).put('_').putU64(outIdx++);
        cold->name = nm.intern();
        cold->loc = b->insts[0]->loc;
        cold->noinline = true;

        // Replace b's body with Call(cold, liveIn...) + Ret
        bool trap = coldTrap(b);
        Loc cloc = b->insts.n ? b->insts[0]->loc : f->loc;
        for (Inst* i : b->insts) {
          dropArgs(i);
          i->dead = true;
        }
        b->insts.clear();
        Inst* call = make(f, b, Op::Call, cold->retTy, cloc);
        call->imm = cold->index;
        for (Inst* p : liveIn)
          addArg(call, p);
        b->insts.push(call);
        Inst* ret = make(f, b, Op::Ret, IT_VOID, cloc);
        if (trap)
          ret->imm = RET_NEVER;
        else if (cold->retVal)
          addArg(ret, call);
        b->insts.push(ret);
        f->cfgEpoch++;
        irEpoch++;
      }
    }
  }

  // parameters of private functions that every call passes the same constant
  // are that constant (interprocedural constant propagation: Callahan, Cooper,
  // Kennedy and Torczon, SIGPLAN 1986), also through calls of its own
  RIVR_NOINLINE void constantParams() {
    u32 nf = M.funcs.n;
    Vec<u8> known;
    for (IRFunc* f : M.funcs)
      known.push(!f->exported && !f->weak && f->blocks.n &&
                 !(M.hasMain && f->index == M.mainIdx) &&
                 !(M.argsFn && S(f->name) == std::string_view(M.argsFn)) &&
                 !(f->loc.file < srcFiles.n && std::string_view(srcFiles[f->loc.file].name) == "<builtin>"));
    for (const Global& gl : M.globals)
      for (const GlobalRef& r : gl.refs)
        if (r.func)
          known[r.index] = 0;
    for (IRFunc* f : M.funcs)
      for (Block* b : f->blocks)
        for (Inst* i : b->insts)
          if (!i->dead && i->op == Op::Func)
            known[(u32)i->imm] = 0;
    // a parameter: the arguments not known to be its constant v, and the
    // parameters it is passed on to
    struct Param {
      Inst* p;
      u32 fn, at, open, to;
      i64 v;
      bool has, no;
    };
    struct Edge {
      u32 to, next;
    };
    Vec<Param> ps;
    Vec<Edge> edges;
    Vec<u32> first, ids, wl;
    for (IRFunc* f : M.funcs) {
      first.push(ps.n);
      if (known[f->index])
        for (Block* b : f->blocks)
          for (Inst* i : b->insts)
            if (!i->dead && i->op == Op::Arg)
              ps.push(Param{i, f->index, (u32)i->imm, 0, ~0u, 0, false, i->aux != 0});
    }
    first.push(ps.n);
    auto meet = [](Param& q, i64 v) {
      q.no |= q.has && q.v != v;
      q.has = true;
      q.v = v;
    };
    for (IRFunc* f : M.funcs) {
      ids.assign(f->nextId, ~0u);
      for (u32 k = first[f->index]; k < first[f->index + 1]; k++)
        ids[ps[k].p->id] = k;
      for (Block* b : f->blocks)
        for (Inst* i : b->insts) {
          if (i->dead || i->op != Op::Call)
            continue;
          u32 g = (u32)i->imm;
          for (u32 k = first[g]; k < first[g + 1]; k++) {
            Param& q = ps[k];
            Inst* a = q.at < i->args.n ? i->args[q.at] : nullptr;
            if (a && f->index == g && a->op == Op::Arg && (u32)a->imm == q.at)
              continue;
            if (a && a->op == Op::Const && a->ty == q.p->ty) {
              meet(q, a->imm);
            } else if (a && a->op == Op::Arg && a->ty == q.p->ty && ids[a->id] != ~0u) {
              Param& from = ps[ids[a->id]];
              edges.push(Edge{k, from.to});
              from.to = edges.n - 1;
              q.open++;
            } else {
              q.no = true;
            }
          }
        }
    }
    Vec<u8> touched;
    touched.assign(nf, 0);
    auto settle = [&](u32 k) {
      Param& q = ps[k];
      if (q.open || !q.has || q.no)
        return;
      q.p->op = Op::Const;
      q.p->imm = q.v;
      q.p->size = 0;
      q.p->sign = false;
      q.p->zeroAbove = q.p->lowBits = q.p->signBits = 0;
      touched[q.fn] = 1;
      irEpoch++;
      wl.push(k);
    };
    for (u32 k = 0; k < ps.n; k++)
      settle(k);
    while (wl.n) {
      const Param q = ps[wl.back()];
      wl.pop();
      for (u32 e = q.to; e != ~0u; e = edges[e].next) {
        Param& t = ps[edges[e].to];
        meet(t, q.v);
        t.open--;
        settle(edges[e].to);
      }
    }
    for (u32 g = 0; g < nf; g++)
      if (touched[g]) {
        Opt opt(M, M.funcs[g]);
        opt.simplify();
        opt.foldBranches();
        irCleanup(M.funcs[g]);
      }
  }

  // has f an instruction whose immediate is a parameter yet?
  static bool machOpen(const IRFunc* f) {
    if (!f->alwaysInline)
      return false;
    i64 v;
    for (Block* b : f->blocks)
      for (Inst* i : b->insts)
        for (u32 k = i->args.n - (i->dead ? 0 : machConsts(i)); k < i->args.n; k++)
          if (!machConst(i->args[k], v))
            return true;
    return false;
  }

  // -O0: only what always is, callees first
  RIVR_NOINLINE void runAlways() {
    Vec<u32> comp;
    Vec<Vec<u32>> sccs;
    components(comp, sccs);
    hasBuildError = true;  // (the sites of errors)
    Vec<Inst*> calls;
    for (Vec<u32>& c : sccs)
      for (u32 fi : c) {
        IRFunc* f = M.funcs[fi];
        calls.clear();
        for (u32 k = 0; k < f->blocks.n; k++) {
          Block* b = f->blocks[k];
          b->id = k;
          for (u32 ii = b->insts.n; ii-- > 0;) {
            Inst* i = b->insts[ii];
            if (i->dead || i->op != Op::Call || comp[(u32)i->imm] == comp[fi])
              continue;
            IRFunc* g = M.funcs[(u32)i->imm];
            if (g->alwaysInline && g->blocks.n && !g->noinline && !hasOwnFrame(g))
              calls.push(i);
          }
        }
        for (Inst* i : calls)
          if (!i->dead && i->bb->reachable)
            inlineCall(f, i, M.funcs[(u32)i->imm]);
        if (!calls.n)
          continue;
        irCleanup(f);
        if (f->hasEh)
          demoteOverPads(M, f);
      }
  }

  RIVR_NOINLINE void run(bool program, bool release) {
    if (release)  // (--dump-ir shows the functions as written)
      constantParams();
    specializeCalls();
    Vec<u8> coldFn;
    splitEarlyReturn(coldFn);
    outlineColdBlocks(coldFn);
    coldFn.resize(M.funcs.n);
    Vec<u32> comp, sites, remSites;
    Vec<Vec<u32>> sccs;
    components(comp, sccs);
    sites.resize(M.funcs.n);
    Vec<u8> pinned;
    pinned.assign(M.funcs.n, 0);
    for (const Global& gl : M.globals)
      for (const GlobalRef& r : gl.refs)
        if (r.func)
          pinned[r.index] = 1;
    hasBuildError = false;
    for (IRFunc* f : M.funcs) {
      if ((!program && f->exported && (!f->weak || f->replaceable)) || (M.hasMain && f->index == M.mainIdx) ||
          (M.argsFn && S(f->name) == std::string_view(M.argsFn)) ||
          (f->loc.file < srcFiles.n && std::string_view(srcFiles[f->loc.file].name) == "<builtin>"))
        pinned[f->index] = 1;
      for (Block* b : f->blocks)
        for (Inst* i : b->insts) {
          if (i->dead)
            continue;
          if (i->op == Op::Call)
            sites[(u32)i->imm]++;
          else if (i->op == Op::Func)
            pinned[(u32)i->imm] = 1;
          else if (i->op == Op::BuildError || machConsts(i))
            hasBuildError = true;
        }
    }
    // how often functions always inlined are copied, callers first
    auto always = [](IRFunc* g) { return g->inlineHint && !g->weak && !g->softInline; };
    Vec<u32> copies;
    copies.assign(M.funcs.n, 1);
    for (u32 c = sccs.n; c-- > 0;)
      for (u32 fi : sccs[c])
        for (Block* b : M.funcs[fi]->blocks)
          for (Inst* i : b->insts)
            if (!i->dead && i->op == Op::Call && always(M.funcs[(u32)i->imm])) {
              u32& n = copies[(u32)i->imm];
              n = std::min(n + copies[fi], GROWTH);
            }
    remSites.resize(M.funcs.n);
    for (u32 k = 0; k < M.funcs.n; k++)
      remSites[k] = sites[k];
    Vec<u32> costs;
    for (IRFunc* f : M.funcs) {
      // Count a byte pack or unpack in a straight-line inline helper as
      // the wide access it becomes, before its callers inherit the cost.
      if (M.level >= 2 && f->inlineHint && f->blocks.n == 1) {
        Opt opt(M, f);
        opt.combineLoads(f->blocks[0]);
        opt.combineStores(f->blocks[0]);
        if (opt.changed)
          irCleanup(f);
      }
      costs.push(cost(M, f));
    }
    // functions that read their register stack frame (Op::Bsp) keep it
    Vec<u8> own;
    for (IRFunc* f : M.funcs)
      own.push(hasOwnFrame(f));
    Vec<u64> slotBytes;
    isLeaf.resize(M.funcs.n);
    slotBytes.resize(M.funcs.n);
    for (u32 fi = 0; fi < M.funcs.n; fi++) {
      IRFunc* f = M.funcs[fi];
      isLeaf[fi] = leaf(f);
      u64 sb = 0;
      for (const Slot& s : f->slots)
        sb += s.size;
      slotBytes[fi] = sb;
    }
    Vec<u8> preOpted;
    preOpted.assign(M.funcs.n, 0);
    Vec<u8> noThrow;
    noThrow.assign(M.funcs.n, 0);
    for (const IRFunc* f : M.funcs)
      noThrow[f->index] = f->nothrow;
    auto computeNoThrow = [&](IRFunc* f) -> u8 {
      if (f->nothrow || !f->blocks.n || f->hasEh)
        return f->nothrow;
      for (Block* b : f->blocks)
        for (Inst* i : b->insts) {
          if (i->dead)
            continue;
          if ((i->op == Op::CallInd && !i->vol) || i->op == Op::Asm)
            return 0;
          if (i->op == Op::Call && !i->vol) {
            u32 ci = (u32)i->imm;
            if (ci >= noThrow.n || !noThrow[ci])
              return 0;
          }
        }
      return 1;
    };
    auto preOpt = [&](IRFunc* g) {
      if (preOpted[g->index])
        return;
      preOpted[g->index] = 1;
      Opt opt(M, g);
      opt.inlineMemCalls();
      opt.sroa();
      opt.promote();
      opt.simplify();
      u64 c0 = g->cfgEpoch;
      opt.foldBranches();
      if (g->cfgEpoch != c0) {
        irCleanup(g);
        opt.changed = false;
      }
      opt.mergeBlocks();
      if (opt.changed)
        irCleanup(g);
    };
    Vec<double> times, freq, rel, calleeFreq;
    times.assign(M.funcs.n, -1);
    Vec<Inst*> calls;
    Vec<u8> atEntry;
    Vec<u8> inLoop;
    for (Vec<u32>& c : sccs)
      for (u32 fi : c) {
        IRFunc* f = M.funcs[fi];
        // A function that starts larger than GROWTH still gets a bounded budget
        // for small callees; zero-growth callees (<= SIZE_SMALL) are always
        // eligible because they do not increase caller size.
        u32 growthCap = costs[fi] + GROWTH / 2 > GROWTH ? costs[fi] + GROWTH / 2 : GROWTH;
        u32 hintCap = costs[fi] + HINT_GROWTH > HINT_GROWTH ? costs[fi] + HINT_GROWTH : HINT_GROWTH;
        calls.clear();
        atEntry.clear();
        // block ids as the analyses renumber them, before anything is kept by them
        for (u32 k = 0; k < f->blocks.n; k++)
          f->blocks[k]->id = k;
        // not on a path that throws: cold, and throw's runtime keeps its frame;
        // collect each block's calls last to first so multi-block splits move only the tail
        for (Block* b : f->blocks) {
          bool isNever = b->term() && b->term()->op == Op::Ret && b->term()->imm == RET_NEVER;
          bool entry = b == f->blocks[0];
          for (u32 ii = b->insts.n; ii-- > 0;) {
            Inst* i = b->insts[ii];
            if (!i->dead && i->op == Op::Call && comp[(u32)i->imm] != comp[fi]) {
              // In RET_NEVER (throw / EH cleanup) blocks, only inline trivial
              // callees (e.g. empty destructors) so throw frames stay intact
              // while dead trivial weak destructors disappear.
              if (isNever && costs[(u32)i->imm] > TINY_SMALL && !machOpen(M.funcs[(u32)i->imm]))
                continue;
              calls.push(i);
              atEntry.push(entry);
            }
          }
        }
        // Identify cold call sites (dominated by <=5% hinted/PGO branch or 0 PGO hits)
        Vec<u8> coldBlk;
        coldBlk.assign(f->blocks.n, 0);
        bool hasPgo = M.hasPgo && f->pgoCounts.n == f->blocks.n && f->pgoEntry > 0;
        for (Block* b : f->blocks) {
          if (hasPgo && f->pgoCounts[b->id] == 0) {
            coldBlk[b->id] = 1;
            continue;
          }
          if (b->preds.n == 1) {
            Inst* pt = b->preds[0]->term();
            if (pt && pt->op == Op::CondBr && pt->aux && pt->tgt[0] != pt->tgt[1]) {
              u32 prob = pt->tgt[0] == b ? (pt->aux - 1) : (1000 - (pt->aux - 1));
              if (prob <= 50)
                coldBlk[b->id] = 1;
            }
          }
        }
        // the sites' frequencies where a callee's size decides, and what the budget can take
        double time = -1;
        u64 reach = costs[fi];
        for (Inst* i : calls) {
          u32 t = (u32)i->imm;
          if (!M.size && time < 0 && costs[t] > SIZE_SMALL && M.funcs[t]->blocks.n && !always(M.funcs[t]))
            time = timeOf(M, f, freq, &rel);
          if (costs[fi] + costs[t] <= growthCap)
            reach += costs[t];
        }
        Vec<Vec<Inst*>> slotInsts;
        bool slotsValid = false;
        auto runs = [&](Inst* call) { return time < 0 ? 1 : call->bb->id < rel.n ? rel[call->bb->id]
                                                                                 : 0; };
        // the call sequence's part of the time of f and the callee
        auto share = [&](Inst* call) {
          u32 t = (u32)call->imm;
          if (time <= 0)
            return 0.0;
          if (times[t] < 0)
            times[t] = timeOf(M, M.funcs[t], calleeFreq);
          double n = call->bb->id < freq.n ? freq[call->bb->id] : 0;
          return n * SIZE_SMALL / (time + n * times[t]);
        };
        // Where the caller's budget can bind, the sites in the order of their
        // benefit per size (Arnold, Fink, Sarkar, Sweeney, "A comparative study
        // of static and profile-based heuristics for inlining", DYNAMO 2000).
        if (calls.n > 1 && reach > growthCap) {
          Vec<u32> ord;
          Vec<double> key;
          ord.resize(calls.n);
          for (u32 k = 0; k < calls.n; k++) {
            ord[k] = k;
            key.push(coldBlk[calls[k]->bb->id] ? -1 : sqrt(sqrt(runs(calls[k]))) / (costs[(u32)calls[k]->imm] + 1));
          }
          msort(ord, [&](u32 a, u32 b) { return key[a] != key[b] ? key[a] > key[b] : a < b; });
          Vec<Inst*> sc;
          Vec<u8> se;
          sc.resize(calls.n);
          se.resize(calls.n);
          for (u32 k = 0; k < calls.n; k++) {
            sc[k] = calls[ord[k]];
            se[k] = atEntry[ord[k]];
          }
          calls = std::move(sc);
          atEntry = std::move(se);
        }
        bool cyclicValid = false, inlined = false, inlinedInd = false, cleanup = false, devirtDone = false;
        for (u32 ci = 0; ci < calls.n || (inlinedInd && !devirtDone && M.level >= 2);) {
          if (ci == calls.n) {
            devirtDone = true;
            Vec<Inst*> indCalls;
            for (Block* b : f->blocks)
              for (Inst* i : b->insts)
                if (!i->dead && i->op == Op::CallInd && i->args[0]->op != Op::Func)
                  indCalls.push(i);
            if (!indCalls.n)
              break;
            if (cleanup) {
              irCleanup(f);
              cleanup = false;
            }
            Opt opt(M, f);
            opt.simplify();
            u64 c0 = f->cfgEpoch;
            opt.foldBranches();
            if (f->cfgEpoch != c0) {
              irCleanup(f);
              opt.changed = false;
              opt.simplify();
            }
            cleanup = true;
            costs[fi] = cost(M, f);
            if (time >= 0)
              time = timeOf(M, f, freq, &rel);
            for (Inst* ic : indCalls)
              if (!ic->dead && ic->bb->reachable && ic->op == Op::Call && comp[(u32)ic->imm] != comp[fi] &&
                  !(ic->bb->term() && ic->bb->term()->op == Op::Ret && ic->bb->term()->imm == RET_NEVER)) {
                calls.push(ic);
                atEntry.push(ic->bb == f->blocks[0]);
                remSites[(u32)ic->imm]++;
                cyclicValid = false;
              }
            continue;
          }
          Inst* call = calls[ci];
          bool entry = atEntry[ci];
          ci++;
          if (call->dead || !call->bb->reachable)
            continue;
          IRFunc* g = M.funcs[(u32)call->imm];
          if (own[g->index] || coldFn[g->index] || !g->blocks.n || g->noinline)
            continue;
          auto coldBlock = [&](Block* b) { return b->id < coldBlk.n && coldBlk[b->id]; };
          bool isColdSite = coldBlock(call->bb);
          bool hardHint = always(g);
          // don't pull a multi-page frame from a conditional call into the caller
          if (!hardHint && !entry && slotBytes[g->index] >= 4096)
            continue;
          u32 gc = callCost(g, call, costs[g->index]);
          auto inCycle = [&](Block* b) {
            if (!cyclicValid) {
              cyclic(f, inLoop);
              cyclicValid = true;
            }
            return inLoop[b->id] != 0;
          };
          auto loopSite = [&]() {
            return (hasPgo && call->bb->id < f->pgoCounts.n && f->pgoCounts[call->bb->id] >= 4 * f->pgoEntry) ||
                   inCycle(call->bb);
          };
          // A single call moves the body unless the caller itself is copied.
          bool once = (program || !g->exported || g->weak) && sites[g->index] == 1 &&
                      (!f->inlineHint || (f->weak && g->weak && gc <= 4 * SMALL)) &&
                      !(M.hasMain && g->index == M.mainIdx);
          // Keep large conditional loops separate unless most iterations of a
          // loop call them and the callee can disappear.
          if (once && !entry && gc > 2 * SMALL && hasLoop(g))
            once = !M.size && M.level >= 2 && gc <= SITE_MAX && !pinned[g->index] && runs(call) >= SITE_FREQ / 2;
          bool soft = g->softInline && g->inlineHint && !g->weak;
          // a local structure used in a loop that runs leaves memory with its last calls
          auto frees = [&]() {
            auto inlines = [&](IRFunc* t) {
              if (!t->blocks.n || own[t->index] || t->noinline || t->variadic || t->hasAlloca || t->hasEh ||
                  t->returnsTwice || comp[t->index] == comp[fi] ||
                  (costs[t->index] > SITE_MAX && (!t->inlineHint || t->weak || t->softInline)))
                return false;
              preOpt(t);
              return true;
            };
            for (Inst* a : call->args) {
              i64 off;
              Inst* s = addrBase(a, off);
              if (s->op != Op::Slot)
                continue;
              bool scalar = true, loop = false;
              auto visit = [&](Inst* u) { loop = loop || (!f->cold && !coldBlock(u->bb) && inCycle(u->bb)); };
              if (!slotsValid) {
                slotInsts.clear();
                slotInsts.resize(f->slots.n);
                for (Block* b : f->blocks)
                  for (Inst* i : b->insts)
                    if (!i->dead && i->op == Op::Slot && (u64)i->imm < slotInsts.n)
                      slotInsts[(u32)i->imm].push(i);
                slotsValid = true;
              }
              if ((u64)s->imm < slotInsts.n)
                for (Inst* i : slotInsts[(u32)s->imm])
                  if (scalar && !i->dead)
                    scalar = localAfterInline(i, inlines, visit);
              if (scalar && loop)
                return true;
            }
            return false;
          };
          if ((g->cold || (isColdSite && !hardHint && gc > SIZE_SMALL)) &&
              (M.size || M.level < 2 || gc > SOFT_SMALL || !frees()))
            continue;
          // about what the call takes itself; a single-block callee passed a
          // stack slot (e.g. a small constructor) lets SROA remove the slot,
          // its zeroing, address and reload
          u32 callSize = M.size >= 2 ? TINY_SMALL : SIZE_SMALL;
          if (M.size && g->blocks.n == 1)
            for (Inst* a : call->args)
              if (a->op == Op::Slot) {
                callSize += 2;
                break;
              }
          bool want = gc <= callSize || machOpen(g);
          if (!want && costs[fi] + gc <= (hardHint ? hintCap : growthCap)) {
            want = hardHint || once;
            if (!want && !M.size) {
              // a candidate counts by its simplified body
              if (M.level >= 2 && !preOpted[g->index] && costs[g->index] <= SITE_MAX) {
                preOpt(g);
                costs[g->index] = cost(M, g);
                isLeaf[g->index] = leaf(g);
                times[g->index] = -1;
                gc = callCost(g, call, costs[g->index]);
              }
              // The size a site is worth follows its frequency by the fourth root
              // (estimated frequencies are weak evidence): SMALL in a loop's
              // body, at least another call sequence.
              u32 lim = SIZE_SMALL + std::max(SIZE_SMALL, (u32)((SMALL - SIZE_SMALL) * sqrt(sqrt(runs(call) / SITE_FREQ))));
              bool lf = isLeaf[g->index] && M.level < 3 && gc <= 2 * SMALL;
              // -O3, hints and a leaf in a loop, whose call is the overhead: twice
              // SMALL; other leaves by the part of the time their call takes, that
              // at 1/SPEEDUP
              if (M.level >= 3 || g->inlineHint || (lf && loopSite()))
                lim = 2 * SMALL;
              else if (lf && M.level >= 2 && isTailCall(call))
                lim = std::max(lim, 3 * SMALL / 2);
              if (lf && gc > lim)
                lim = std::max(lim, (u32)(std::min(share(call) * SPEEDUP, 1.0) * 2 * SMALL));
              // C's 'inline' functions, unless many copies of the caller take them along
              if (soft && (u64)gc * copies[fi] <= GROWTH / 2)
                lim = SOFT_SMALL;
              want = gc <= lim || (M.level >= 2 && gc <= SOFT_SMALL && frees());
            }
          }
          if (!want)
            continue;
          if (M.level >= 2 && sites[g->index] > 1 && g->blocks.n)
            preOpt(g);
          u32 oldN = f->blocks.n;
          u8 bIn = cyclicValid ? inLoop[call->bb->id] : 0;
          double bRuns = runs(call), bFreq = call->bb->id < freq.n ? freq[call->bb->id] : 0;
          u32 cc = instCost(M, call);
          if (!inlinedInd)
            for (Block* gb : g->blocks)
              for (Inst* gi : gb->insts)
                if (!gi->dead && gi->op == Op::CallInd) {
                  inlinedInd = true;
                  break;
                }
          bool returned = inlineCall(f, call, g);
          slotsValid = false;
          // Even a root can retain dead CallRes pieces or an unreachable continuation.
          cleanup |= inlPieces.n != 0 || !returned;
          if (remSites[g->index])
            remSites[g->index]--;
          bool discard = release && !remSites[g->index] && !pinned[g->index];
          bool revisit = M.level >= 2 && !M.size && !isLeaf[g->index];
          for (Block* gb : g->blocks)
            for (Inst* gi : gb->insts) {
              if (gi->dead || gi->op != Op::Call)
                continue;
              u32 t = (u32)gi->imm;
              Inst* copy = inlIm[gi->id];
              if (!copy) {
                if (discard && remSites[t])
                  remSites[t]--;
                continue;
              }
              if (!discard)
                remSites[t]++;
              if (coldTrap(gb) || comp[t] == comp[fi] || comp[t] == comp[g->index])
                continue;
              // a function's only call that moved here with its wrapper
              if (discard && remSites[t] == 1 && !pinned[t]) {
                calls.push(copy);
                atEntry.push(copy->bb == f->blocks[0]);
                continue;
              }
              // Revisit a leaf when inlining the wrapper exposed a constant
              // argument or a local structure (frees).
              if (!revisit || !isLeaf[t] || costs[t] <= SIZE_SMALL || costs[t] > SITE_MAX)
                continue;
              i64 v;
              for (u32 k = 0; k < gi->args.n; k++)
                if ((paramBit(gi->args[k]) && constantArg(copy->args[k], v)) ||
                    (addrBase(copy->args[k], v)->op == Op::Slot && addrBase(gi->args[k], v)->op != Op::Slot)) {
                  calls.push(copy);
                  atEntry.push(copy->bb == f->blocks[0]);
                  break;
                }
            }
          if (discard) {
            g->blocks.reset();
            g->slots.reset();
            g->rpo.reset();
            g->domOrder.reset();
            g->domIdom.reset();
            g->A.reset();
          }
          costs[fi] = costs[fi] + gc > cc ? costs[fi] + gc - cc : 0;
          while (time >= 0 && freq.n < f->blocks.n) {
            freq.push(bFreq);
            rel.push(bRuns);
          }
          if (!returned) {
            cyclicValid = false;
          } else if (cyclicValid) {
            inLoop.resize(f->blocks.n);
            for (u32 k = oldN; k < f->blocks.n; k++)
              inLoop[k] = bIn;
          }
          inlined = true;
        }
        // Bounded 1-level self-inlining for tiny acyclic tree-recursive functions (e.g. fib):
        // cuts exponential dynamic call count by ~2x while preserving sibling/tail recursion.
        if (!M.size && M.level >= 2 && !f->noinline && !f->cold && !own[fi] && !f->hasEh && !f->variadic &&
            f->blocks.n > 0 && f->blocks.n <= 12 && !f->blocks[0]->preds.n && costs[fi] <= 36 && !hasLoop(f)) {
          Vec<Inst*> selfCalls;
          for (Block* b : f->blocks)
            for (u32 ii = b->insts.n; ii-- > 0;) {
              Inst* i = b->insts[ii];
              if (!i->dead && i->op == Op::Call && (u32)i->imm == fi && !(i->aux & CALL_TAIL))
                selfCalls.push(i);
            }
          if (selfCalls.n == 2) {
            IRFunc snap;
            snap.name = f->name;
            snap.loc = f->loc;
            snap.index = f->index;
            snap.nparams = f->nparams;
            snap.retVal = f->retVal;
            snap.retTy = f->retTy;
            for (u8 t : f->paramTy)
              snap.paramTy.push(t);
            for (Slot& s : f->slots)
              snap.slots.push(s);
            for (InlineSite s : f->sites)
              snap.sites.push(s);
            for (DbgVar v : f->dbgVars)
              snap.dbgVars.push(v);
            Vec<Block*> bm;
            for (u32 k = 0; k < f->blocks.n; k++) {
              f->blocks[k]->id = k;
              Block* nb = block(&snap, nullptr);
              nb->rare = f->blocks[k]->rare;
              nb->id = k;
              bm.push(nb);
              snap.blocks.push(nb);
            }
            Vec<Inst*> im;
            im.resize(f->nextId);
            cloneRegion(
                &snap, f->blocks, bm, im, [](Block*, Inst*) { return false; }, [](Block*) { return true; },
                [&](Block*, Inst* i) {
                  Inst* c = im[i->id];
                  for (Inst* a : i->args)
                    addArg(c, im[a->id]);
                });
            for (Inst* sc : selfCalls)
              if (!sc->dead && sc->bb->reachable) {
                inlineCall(f, sc, &snap);
                inlined = true;
                cleanup = true;
              }
            if (inlined)
              costs[fi] = cost(M, f);
          }
        }
        if (f->callDeopts.n) {
          if (f->blocks.n)
            irCleanup(f);
          f->callDeopts.clear();
        }
        if (inlined) {
          if (remSites[fi] || cleanup)
            irCleanup(f);
          isLeaf[fi] = leaf(f);
          u64 sb = 0;
          for (const Slot& s : f->slots)
            sb += s.size;
          slotBytes[fi] = sb;
        }
        if (f->hasEh && pruneDeadEh(f, &noThrow)) {
          irCleanup(f);
          own[fi] = hasOwnFrame(f);
          costs[fi] = cost(M, f);
          isLeaf[fi] = leaf(f);
        }
        if (inlined && f->hasEh)
          demoteOverPads(M, f);
        noThrow[fi] = computeNoThrow(f);
        if (M.emitEhFrame)
          for (Block* b : f->blocks)
            for (Inst* i : b->insts)
              i->vol &= i->op != Op::Call || (u64)i->imm >= noThrow.n || !noThrow[(u32)i->imm];
      }
  }
};

}  // namespace

void inlineCalls(IRModule& m, bool program, bool release) {
  Inliner in(m);
  in.run(program, release);
}

void inlineAlways(IRModule& m) {
  Inliner in(m);
  in.runAlways();
}
