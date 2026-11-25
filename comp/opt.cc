// rivr - SSA optimizations
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// -O1 iterates to a fixpoint: constant folding and algebraic simplification,
// folding of constant branches, merging of straight-line blocks, dominator
// based common subexpression elimination, removal of extensions whose users
// only read low bits, and dead code removal by irCleanup. Instructions are never moved, so the order constraints of the
// backends (phis first, CallHi right after its call) stay intact.
#include "simplify.h"

namespace {

struct Opt {
  IRModule& M;
  IRFunc* f;
  bool changed = false;

  Opt(IRModule& m, IRFunc* fn) : M(m), f(fn) {}

  static bool isC(Inst* i) { return i->op == Op::Const; }
  static bool isK(Inst* i, i64 v) { return isC(i) && !isFloatTy(i->ty) && i->imm == v; }

  void kill(Inst* i) {
    for (Inst* a : i->args) removeUser(a, i);
    i->args.clear();
    i->dead = true;
    changed = true;
  }
  void replace(Inst* i, Inst* by) {
    replaceAllUses(i, by);
    kill(i);
  }
  // turns i into a constant in place, keeping its users and position
  void toConst(Inst* i, i64 v, u8 ty) {
    for (Inst* a : i->args) removeUser(a, i);
    i->args.clear();
    i->op = Op::Const;
    i->ty = ty;
    i->imm = ty == IT_W ? canonW(v, M.wordBits) : v;
    changed = true;
  }

  // a new constant right before at, in its block
  Inst* constBefore(Inst* at, i64 v, u8 ty) {
    Inst* k = M.A.make<Inst>();
    k->op = Op::Const;
    k->ty = ty;
    k->imm = v;
    k->id = f->nextId++;
    k->bb = at->bb;
    k->loc = at->loc;
    for (u32 j = 0; j < at->bb->insts.n; j++)
      if (at->bb->insts[j] == at) { at->bb->insts.insert(j, k); break; }
    return k;
  }
  static void setArg(Inst* i, u32 n, Inst* v) {
    removeUser(i->args[n], i);
    i->args[n] = v;
    v->users.push(i);
  }

  static bool binary(Op o) {
    return (o >= Op::Add && o <= Op::RotR) || isCmp(o) || (o >= Op::FAdd && o <= Op::FDiv) || isFCmp(o) ||
           o == Op::MulHU;
  }
  static bool unary(Op o) {
    switch (o) {
    case Op::Neg: case Op::Not: case Op::SExt: case Op::ZExt: case Op::FNeg:
    case Op::IToF: case Op::FToI: case Op::FConv: case Op::Ext64: case Op::Trunc64:
      return true;
    default: return false;
    }
  }

  // !(a < b) is b <= a for integers, used when a compare feeds a boolean not
  static bool invert(Inst* c) {
    switch (c->op) {
    case Op::Eq: c->op = Op::Ne; return true;
    case Op::Ne: c->op = Op::Eq; return true;
    case Op::LtS: c->op = Op::LeS; break;
    case Op::LeS: c->op = Op::LtS; break;
    case Op::LtU: c->op = Op::LeU; break;
    case Op::LeU: c->op = Op::LtU; break;
    default: return false;
    }
    std::swap(c->args[0], c->args[1]);
    return true;
  }

  bool simplifyInst(Inst* i) {
    i64 r;
    if (binary(i->op)) {
      Inst* a = i->args[0], *b = i->args[1];
      u8 rty = isCmp(i->op) || isFCmp(i->op) ? (u8)IT_W : i->ty;
      Simplified s;
      if (simplifyBinary(i->op, a, b, M.wordBits, s, (u32)i->imm)) {
        if (s.value) replace(i, s.value);
        else toConst(i, s.k, rty);
        return true;
      }
      if (!isFloatTy(a->ty) && i->ty != IT_I64) {
        // x - c becomes x + -c, so equal sums meet in CSE
        if (i->op == Op::Sub && isC(b)) {
          setArg(i, 1, constBefore(i, canonW((i64)(0 - (u64)b->imm), M.wordBits), b->ty));
          i->op = Op::Add;
          changed = true;
          return true;
        }
        // strength reduction of a multiplication by a power of two
        if (i->op == Op::Mul && isC(b) && b->imm > 1 && isPow2((u64)b->imm)) {
          setArg(i, 1, constBefore(i, log2u((u64)b->imm), IT_W));
          i->op = Op::Shl;
          changed = true;
          return true;
        }
        // !cmp: invert a compare with no other users
        if (i->op == Op::Xor && isK(b, 1) && isCmp(a->op) && a->users.n == 1 && invert(a)) {
          replace(i, a);
          return true;
        }
      }
      return false;
    }
    if (unary(i->op)) {
      Inst* a = i->args[0];
      if (isC(a) && foldUnary(i->op, i->ty, a->ty, a->imm, i->imm, i->sign, M.wordBits, r)) { toConst(i, r, i->ty); return true; }
      if ((i->op == Op::Neg || i->op == Op::Not || i->op == Op::FNeg) && a->op == i->op) { replace(i, a->args[0]); return true; }
      // an extension of a value already extended at most as wide
      if ((i->op == Op::SExt || i->op == Op::ZExt) && a->op == i->op && a->imm <= i->imm) { replace(i, a); return true; }
      return false;
    }
    if (i->op == Op::Phi) {
      Inst* same = nullptr;
      for (Inst* a : i->args) {
        if (a == i || a == same) continue;
        if (same) return false;
        same = a;
      }
      if (same) { replace(i, same); return true; }
    }
    return false;
  }

  void simplify() {
    for (bool again = true; again;) {
      again = false;
      for (Block* b : f->blocks)
        for (u32 k = 0; k < b->insts.n; k++) {
          Inst* i = b->insts[k];
          if (!i->dead && simplifyInst(i)) again = true;
        }
    }
  }

  // constant conditions become jumps, the other edge disappears
  void foldBranches() {
    for (Block* b : f->blocks) {
      Inst* t = b->term();
      if (!t || t->op != Op::CondBr) continue;
      Inst* c = t->args[0];
      Block* keep, *drop;
      if (t->tgt[0] == t->tgt[1]) { keep = t->tgt[0]; drop = t->tgt[1]; }
      else if (isC(c)) { keep = c->imm ? t->tgt[0] : t->tgt[1]; drop = c->imm ? t->tgt[1] : t->tgt[0]; }
      else continue;
      removeEdge(b, drop);
      removeUser(c, t);
      t->args.clear();
      t->op = Op::Br;
      t->tgt[0] = keep;
      t->tgt[1] = nullptr;
      changed = true;
    }
  }

  // a block ending in a jump to its only successor, which has no other
  // predecessor, takes over that successor's instructions
  void mergeBlocks() {
    for (Block* b : f->blocks) {
      for (;;) {
        Inst* t = b->term();
        if (!t || t->op != Op::Br) break;
        Block* s = t->tgt[0];
        if (s == b || s == f->blocks[0] || s->preds.n != 1) break;
        for (Inst* p : s->insts)
          if (p->op == Op::Phi && !p->dead) replace(p, p->args[0]);
        b->insts.pop();
        t->dead = true;
        for (Inst* i : s->insts)
          if (!i->dead) { i->bb = b; b->insts.push(i); }
        s->insts.clear();
        b->succs.clear();
        for (Block* x : s->succs) {
          b->succs.push(x);
          for (Block*& p : x->preds)
            if (p == s) p = b;
        }
        s->succs.clear();
        s->preds.clear();
        changed = true;
      }
    }
  }

  // --- dominator based common subexpression elimination ---

  Vec<Block*> rpo;
  Vec<i32> order, idom;     // by block id
  Vec<Vec<Block*>> kids;    // dominator tree

  void postorder(Block* b, Vec<u8>& seen, Vec<Block*>& out) {
    // explicit stack, deep CFGs must not overflow the native stack
    Vec<std::pair<Block*, u32>> st;
    st.push(std::make_pair(b, 0u));
    seen[b->id] = 1;
    while (st.n) {
      auto& top = st.back();
      if (top.second < top.first->succs.n) {
        Block* s = top.first->succs[top.second++];
        if (!seen[s->id]) { seen[s->id] = 1; st.push(std::make_pair(s, 0u)); }
      } else {
        out.push(top.first);
        st.pop();
      }
    }
  }

  // Cooper, Harvey, Kennedy: "A Simple, Fast Dominance Algorithm"
  void dominators() {
    u32 nb = f->blocks.n;
    for (u32 k = 0; k < nb; k++) f->blocks[k]->id = k;
    Vec<u8> seen;
    seen.resize(nb);
    Vec<Block*> po;
    postorder(f->blocks[0], seen, po);
    rpo.clear();
    for (u32 k = po.n; k-- > 0;) rpo.push(po[k]);
    order.resize(nb);
    order.fill(-1);
    for (u32 k = 0; k < rpo.n; k++) order[rpo[k]->id] = (i32)k;
    idom.resize(nb);
    idom.fill(-1);
    idom[0] = 0;
    for (bool again = true; again;) {
      again = false;
      for (u32 k = 1; k < rpo.n; k++) {
        Block* b = rpo[k];
        i32 nd = -1;
        for (Block* p : b->preds) {
          if (idom[p->id] < 0) continue;
          if (nd < 0) { nd = (i32)p->id; continue; }
          i32 x = (i32)p->id, y = nd;
          while (x != y) {
            while (order[x] > order[y]) x = idom[x];
            while (order[y] > order[x]) y = idom[y];
          }
          nd = x;
        }
        if (nd >= 0 && idom[b->id] != nd) { idom[b->id] = nd; again = true; }
      }
    }
    kids.clear();
    kids.resize(nb);
    for (Block* b : rpo)
      if (b->id && idom[b->id] >= 0) kids[idom[b->id]].push(b);
  }

  // chained hash table, scopes undo their insertions in LIFO order
  struct Entry { u64 h; Inst* i; i32 next; };
  Vec<Entry> ents;
  Vec<i32> heads;

  void cseBlock(Block* b) {
    u32 mark = ents.n;
    u32 mask = heads.n - 1;
    for (Inst* i : b->insts) {
      if (!numberable(i)) continue;
      u64 h = valueHash(i);
      Inst* found = nullptr;
      for (i32 e = heads[h & mask]; e >= 0; e = ents[e].next)
        if (ents[e].h == h && valueEqual(ents[e].i, i)) { found = ents[e].i; break; }
      if (found) { replace(i, found); continue; }
      ents.push(Entry{h, i, heads[h & mask]});
      heads[h & mask] = (i32)ents.n - 1;
    }
    for (Block* k : kids[b->id]) cseBlock(k);
    while (ents.n > mark) {
      heads[ents.back().h & mask] = ents.back().next;
      ents.pop();
    }
  }

  void cse() {
    dominators();
    u32 n = 64;
    while (n < f->nextId) n *= 2;
    heads.clear();
    heads.resize(n);
    heads.fill(-1);
    ents.clear();
    cseBlock(f->blocks[0]);
  }

  // --- demanded bits ---

  // low bits of operand k that user u needs, given its own demand du
  u32 needs(Inst* u, u32 k, u32 du) {
    u32 W = M.wordBits;
    switch (u->op) {
    case Op::Add: case Op::Sub: case Op::Mul: case Op::And: case Op::Or: case Op::Xor:
    case Op::Not: case Op::Neg: case Op::Phi:
      return du;
    case Op::Shl: return k ? W : du;
    case Op::RotL: case Op::RotR: return k ? W : (u32)u->imm;
    case Op::SExt: case Op::ZExt: return du < u->imm ? du : (u32)u->imm;
    case Op::Store: return k ? u->size * 8u : W;
    case Op::DbgValue: return 0;
    default: return W;
    }
  }

  // Narrow values are kept sign or zero extended in registers. An extension
  // whose users only read the bits it keeps is removed, so narrow arithmetic
  // runs at word width and is extended where a full value is needed.
  void narrow() {
    Vec<u8> dem;
    dem.resize(f->nextId);
    dem.fill(0);
    for (bool again = true; again;) {
      again = false;
      for (u32 b = f->blocks.n; b-- > 0;) {
        Block* bb = f->blocks[b];
        for (u32 j = bb->insts.n; j-- > 0;) {
          Inst* i = bb->insts[j];
          if (i->dead || i->ty != IT_W) continue;
          u32 d = 0;
          for (Inst* u : i->users) {
            for (u32 k = 0; k < u->args.n && d < M.wordBits; k++)
              if (u->args[k] == i) { u32 n = needs(u, k, u->ty == IT_W ? dem[u->id] : M.wordBits); if (n > d) d = n; }
          }
          if (d != dem[i->id]) { dem[i->id] = (u8)d; again = true; }
        }
      }
    }
    for (Block* bb : f->blocks)
      for (Inst* i : bb->insts)
        if (!i->dead && (i->op == Op::SExt || i->op == Op::ZExt) && dem[i->id] <= i->imm) replace(i, i->args[0]);
  }

  void run() {
    for (u32 round = 0; round < 16; round++) {
      changed = false;
      simplify();
      foldBranches();
      irCleanup(f);
      mergeBlocks();
      irCleanup(f);
      cse();
      irCleanup(f);
      narrow();
      irCleanup(f);
      if (!changed) break;
    }
  }
};

} // namespace

void optimize(IRModule& m, IRFunc* f, u32 level) {
  if (!level) return;
  Opt o(m, f);
  o.run();
}
