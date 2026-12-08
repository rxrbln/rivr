// rivr - function inlining
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Bottom-up over the call graph (strongly connected components, callees
// first), a call to a function outside the caller's component becomes a
// copy of the callee's IR: for small callees, for a function called once
// in a program, and for 'inline' hints. Recursion is never inlined. The
// copy keeps its source positions under a new inline site and its
// variables, so debug information describes inlined frames.
#include "ir.h"

namespace {

const u32 SMALL = 40;           // callees up to this cost are inlined
const u32 GROWTH = 4000;        // a caller grows to at most this cost
const u32 HINT_GROWTH = 20000;  // and for 'inline' hints
const u32 SIZE_SMALL = 10;      // -Os: about what a call costs (LLVM's -Os threshold is a fifth of -O2's)

u32 cost(IRFunc* f) {
  u32 c = 0;
  for (Block* b : f->blocks)
    for (Inst* i : b->insts) {
      if (i->dead)
        continue;
      switch (i->op) {
      case Op::DbgValue:
      case Op::Const:
      case Op::Arg:
      case Op::Slot:
      case Op::SlotEnd:
      case Op::Global:
      case Op::Br:
      case Op::Phi: break;
      case Op::Call:
      case Op::CallInd: c += 1 + i->args.n; break;
      default: c++;
      }
    }
  return c;
}

struct Inliner {
  IRModule& M;
  explicit Inliner(IRModule& m) : M(m) {}

  Inst* make(IRFunc* f, Block* b, Op op, u8 ty, Loc loc) {
    Inst* i = M.A.make<Inst>();
    i->op = op;
    i->ty = ty;
    i->id = f->nextId++;
    i->bb = b;
    i->loc = loc;
    return i;
  }
  Block* block() {
    Block* b = M.A.make<Block>();
    b->sealed = b->reachable = true;
    return b;
  }

  // replaces call in f by a copy of g's body
  void inlineCall(IRFunc* f, Inst* call, IRFunc* g) {
    Block* b = call->bb;
    u32 at = 0;
    while (b->insts[at] != call)
      at++;
    // the instructions after the call continue in a new block
    Block* cont = block();
    for (u32 k = at + 1; k < b->insts.n; k++) {
      b->insts[k]->bb = cont;
      cont->insts.push(b->insts[k]);
    }
    b->insts.resize(at);
    for (Block* s : b->succs) {
      cont->succs.push(s);
      for (Block*& p : s->preds)
        if (p == b)
          p = cont;
    }
    b->succs.clear();

    // sites, slots and variables of the copy follow the caller's
    u32 site = f->sites.n + 1;
    f->sites.push(InlineSite{g->index, call->loc, call->loc.site});
    u32 siteBase = f->sites.n;
    auto mapSite = [&](u32 s) { return s ? siteBase + s : site; };
    for (InlineSite s : g->sites) {
      s.parent = mapSite(s.parent);
      s.call.site = mapSite(s.call.site);
      f->sites.push(s);
    }
    u32 slotBase = f->slots.n, varBase = f->dbgVars.n;
    for (Slot& s : g->slots)
      f->slots.push(s);
    for (DbgVar v : g->dbgVars) {
      v.site = mapSite(v.site);
      if (v.slot >= 0)
        v.slot += (i32)slotBase;
      f->dbgVars.push(v);
    }

    Vec<Block*> bm;
    for (u32 k = 0; k < g->blocks.n; k++) {
      g->blocks[k]->id = k;
      bm.push(block());
    }
    Vec<Inst*> im;
    im.resize(g->nextId);
    for (Inst* i : g->blocks[0]->insts)
      if (i->op == Op::Arg)
        im[i->id] = call->args[(u32)i->imm];
    Vec<std::pair<Block*, Inst*>> rets;
    for (Block* gb : g->blocks) {
      Block* nb = bm[gb->id];
      for (Inst* i : gb->insts) {
        if (i->dead || i->op == Op::Arg)
          continue;
        Loc loc = i->loc;
        loc.site = mapSite(loc.site);
        if (i->op == Op::Ret && i->imm != RET_NEVER) {
          // the callee's variables end where it returns
          for (u32 s = slotBase; s < f->slots.n; s++) {
            Inst* e = make(f, nb, Op::SlotEnd, IT_VOID, loc);
            e->imm = s;
            nb->insts.push(e);
          }
          Inst* j = make(f, nb, Op::Br, IT_VOID, loc);
          j->tgt[0] = cont;
          nb->insts.push(j);
          rets.push(std::make_pair(nb, i));
          continue;
        }
        Inst* c = make(f, nb, i->op, i->ty, loc);
        c->size = i->size;
        c->sign = i->sign;
        c->vol = i->vol;
        c->ptr = i->ptr;
        c->tc = i->tc;
        c->imm = i->imm;
        c->aux = i->aux;
        for (u8 t : i->argTy)
          c->argTy.push(t);
        if (i->op == Op::Slot || i->op == Op::SlotEnd)
          c->imm += slotBase;
        if (i->op == Op::DbgValue)
          c->imm += varBase;
        for (u32 t = 0; t < countof(c->tgt); t++)
          c->tgt[t] = i->tgt[t] ? bm[i->tgt[t]->id] : nullptr;
        im[i->id] = c;
        nb->insts.push(c);
      }
      for (Block* p : gb->preds)
        nb->preds.push(bm[p->id]);
      for (Block* s : gb->succs)
        nb->succs.push(bm[s->id]);
    }
    // operands once every value has its copy, phis refer to later ones
    for (Block* gb : g->blocks)
      for (Inst* i : gb->insts) {
        if (i->dead || i->op == Op::Arg || i->op == Op::Ret)
          continue;
        for (Inst* a : i->args)
          addArg(im[i->id], im[a->id]);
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
    Vec<Inst*> pieces;
    for (Inst* u : call->users)
      if (u->op == Op::CallRes)
        pieces.push(u);
    for (Inst* u : pieces) {
      if (rets.n)
        replaceAllUses(u, result((u32)u->imm, u->ty));
      removeUser(call, u);
      u->args.clear();
      u->dead = true;
      irEpoch++;
    }
    Inst* val = call->users.n && rets.n ? result(0, call->ty) : nullptr;
    for (Inst* a : call->args)
      removeUser(a, call);
    call->args.clear();
    if (val)
      replaceAllUses(call, val);
    call->dead = true;
    irEpoch++;
    Block* entry = bm[0];
    if (entry->preds.n)
      fatal("internal: inlined entry block with predecessors");
    Inst* j = make(f, b, Op::Br, IT_VOID, call->loc);
    j->tgt[0] = entry;
    b->insts.push(j);
    b->succs.push(entry);
    entry->preds.push(b);

    // the copy and the continuation follow the call's block
    Vec<Block*> blocks;
    for (Block* x : f->blocks) {
      blocks.push(x);
      if (x != b)
        continue;
      for (Block* c : bm)
        blocks.push(c);
      blocks.push(cont);
    }
    f->blocks = std::move(blocks);
    for (u32 k = 0; k < f->blocks.n; k++)
      f->blocks[k]->id = k;
  }

  // by block of f (ids renumbered): on a cycle of the CFG, a strongly
  // connected component (Tarjan) of several blocks or a self loop
  void cyclic(IRFunc* f, Vec<u8>& in) {
    u32 n = f->blocks.n, next = 0;
    for (u32 k = 0; k < n; k++)
      f->blocks[k]->id = k;
    Vec<u32> index, low, stack;
    Vec<u8> on;
    index.resize(n);
    low.resize(n);
    on.resize(n);
    in.resize(n);
    index.fill(UINT32_MAX);
    on.fill(0);
    in.fill(0);
    Vec<std::pair<u32, u32>> work;
    for (u32 r = 0; r < n; r++) {
      if (index[r] != UINT32_MAX)
        continue;
      work.push(std::make_pair(r, 0u));
      while (work.n) {
        u32 v = work.back().first;
        u32& e = work.back().second;
        Block* b = f->blocks[v];
        if (e == 0 && index[v] == UINT32_MAX) {
          index[v] = low[v] = next++;
          stack.push(v);
          on[v] = 1;
        }
        if (e < b->succs.n) {
          u32 w = b->succs[e++]->id;
          if (w == v)
            in[v] = 1;
          if (index[w] == UINT32_MAX)
            work.push(std::make_pair(w, 0u));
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
        bool many = stack.back() != v;
        u32 w;
        do {
          w = stack.back();
          stack.pop();
          on[w] = 0;
          in[w] |= many;
        } while (w != v);
      }
    }
  }

  // strongly connected components of the call graph, callees first (Tarjan)
  void components(Vec<u32>& comp, Vec<Vec<u32>>& sccs) {
    u32 n = M.funcs.n;
    Vec<Vec<u32>> calls;
    calls.resize(n);
    for (IRFunc* f : M.funcs)
      for (Block* b : f->blocks)
        for (Inst* i : b->insts)
          if (!i->dead && i->op == Op::Call)
            calls[f->index].push((u32)i->imm);
    Vec<u32> index, low, stack;
    Vec<u8> on;
    index.resize(n);
    low.resize(n);
    on.resize(n);
    comp.resize(n);
    index.fill(UINT32_MAX);
    u32 next = 0;
    Vec<std::pair<u32, u32>> work;
    for (u32 r = 0; r < n; r++) {
      if (index[r] != UINT32_MAX)
        continue;
      work.push(std::make_pair(r, 0u));
      while (work.n) {
        u32 v = work.back().first;
        u32& e = work.back().second;
        if (e == 0 && index[v] == UINT32_MAX) {
          index[v] = low[v] = next++;
          stack.push(v);
          on[v] = 1;
        }
        if (e < calls[v].n) {
          u32 w = calls[v][e++];
          if (index[w] == UINT32_MAX)
            work.push(std::make_pair(w, 0u));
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
        Vec<u32>& c = sccs.add();
        u32 w;
        do {
          w = stack.back();
          stack.pop();
          on[w] = 0;
          comp[w] = sccs.n - 1;
          c.push(w);
        } while (w != v);
      }
    }
  }

  static bool leaf(IRFunc* g) {
    for (Block* b : g->blocks)
      for (Inst* i : b->insts)
        if (!i->dead && (i->op == Op::Call || i->op == Op::CallInd))
          return false;
    return true;
  }

  void run(bool program) {
    Vec<u32> comp, sites;
    Vec<Vec<u32>> sccs;
    components(comp, sccs);
    sites.resize(M.funcs.n);
    for (IRFunc* f : M.funcs)
      for (Block* b : f->blocks)
        for (Inst* i : b->insts)
          if (!i->dead && i->op == Op::Call)
            sites[(u32)i->imm]++;
    Vec<u32> costs;
    for (IRFunc* f : M.funcs)
      costs.push(cost(f));
    // functions that read their register stack frame (Op::Bsp) keep it
    Vec<u8> own;
    for (IRFunc* f : M.funcs) {
      bool b = false;
      for (Block* x : f->blocks)
        for (Inst* i : x->insts)
          b |= !i->dead && i->op == Op::Bsp;
      own.push(b);
    }
    Vec<Inst*> calls;
    Vec<u8> inLoop;
    for (Vec<u32>& c : sccs)
      for (u32 fi : c) {
        IRFunc* f = M.funcs[fi];
        calls.clear();
        // not on a path that throws: cold, and throw's runtime keeps its frame
        for (Block* b : f->blocks)
          for (Inst* i : b->insts)
            if (!i->dead && i->op == Op::Call && comp[(u32)i->imm] != comp[fi] &&
                !(b->term() && b->term()->op == Op::Ret && b->term()->imm == RET_NEVER))
              calls.push(i);
        bool cyclicValid = false;
        for (Inst* call : calls) {
          IRFunc* g = M.funcs[(u32)call->imm];
          if (own[g->index])
            continue;
          u32 gc = costs[g->index];
          // once: its body moves, unless into an inline function, whose copies would each take one
          bool once = (program || !g->exported) && sites[g->index] == 1 && !f->inlineHint && !(M.hasMain && g->index == M.mainIdx);
          // a leaf called in a loop: the -O3 budget (its call is all the overhead)
          bool hot = false;
          if (!M.size && M.level < 3 && !g->inlineHint && !once && gc > SMALL && gc <= 2 * SMALL && leaf(g)) {
            if (!cyclicValid) {
              cyclic(f, inLoop);
              cyclicValid = true;
            }
            hot = inLoop[call->bb->id];
          }
          bool want = g->inlineHint ? costs[fi] + gc <= HINT_GROWTH : (gc <= (M.size ? SIZE_SMALL : M.level >= 3 || hot ? 2 * SMALL
                                                                                                                        : SMALL) ||
                                                                       once) &&
                                                                          costs[fi] + gc <= GROWTH;
          if (!want)
            continue;
          inlineCall(f, call, g);
          costs[fi] += gc;
          cyclicValid = false;
        }
      }
  }
};

}  // namespace

void inlineCalls(IRModule& m, bool program) {
  Inliner in(m);
  in.run(program);
}
