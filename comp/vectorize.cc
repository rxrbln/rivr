// rivr - loop vectorization for the target's vector unit
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// An element-wise loop, `while i < n { ... c[i] = f(a[i], b[i]) ...; i += 1 }`
// with a single block body, becomes a vector loop over the lanes of the
// target's vector unit (VecUnit):
// - with partial vectors (RVV, SVE), strip-mined, the last step takes fewer
//   lanes and no scalar remainder is left:
//     while i < n { vl = VLen(n - i); vector body; i += vl }
// - with fixed width vectors (SSE, AVX, NEON, AltiVec, MMX), full vectors
//   while they fit, then the original loop for the remainder:
//     while i + lanes <= n { vector body; i += lanes }  scalar loop
// A check before the loop runs the scalar loop instead when arrays may
// overlap so that a store reaches a later element's load, or when the unit
// needs aligned accesses and an array is not aligned.
#include "fold.h"

namespace {

struct Vectorizer {
  IRModule& M;
  IRFunc* f;
  const VecUnit& U;
  Block *H = nullptr, *B = nullptr, *P = nullptr, *X = nullptr;
  Inst *iv = nullptr, *inc = nullptr, *n = nullptr, *i0 = nullptr, *cmp = nullptr;
  u8 lane = IT_VOID;  // vector type of the loop
  u32 S = 0;          // lane bytes
  struct Mem { Inst* op; Inst* base; i64 disp; };
  Vec<Mem> mem;           // loads and stores in body order
  Vec<u8> role;           // by id: 1 lane value, 2 address, 3 increment
  Vec<Inst*> vmap, splats, inG;  // by original id
  Block* G = nullptr;  // the guard: checks and splats
  Loc loc;
  // the scaled index and the addresses of the body being emitted, one per
  // array and displacement
  Block* bodyB = nullptr;
  Inst* bodyIdx = nullptr, *bodyScaled = nullptr;
  Vec<Mem> bodyAddr;

  Vectorizer(IRModule& m, IRFunc* fn) : M(m), f(fn), U(m.vec) {}

  bool inLoop(Inst* x) { return x->bb == H || x->bb == B; }
  static bool constLike(Inst* x) { return x->op == Op::Const || x->op == Op::Slot || x->op == Op::Global; }
  bool invariant(Inst* x) { return !inLoop(x) || constLike(x); }
  static bool dbg(Inst* x) { return x->op == Op::DbgValue; }
  u32 caps() const { return U.caps[lane - IT_V8]; }

  // --- recognition ---

  // address = base + (iv << log2 S) + disp, with an invariant base
  bool address(Inst* a, Inst*& base, i64& disp) {
    disp = 0;
    while (a->op == Op::Add && a->args[1]->op == Op::Const && inLoop(a)) { disp += a->args[1]->imm; role[a->id] = 2; a = a->args[0]; }
    if (a->op != Op::Add || !inLoop(a)) return false;
    for (u32 k = 0; k < 2; k++) {
      Inst* t = a->args[k], *b = a->args[1 - k];
      bool idx = S == 1 ? t == iv
                        : t->op == Op::Shl && t->args[0] == iv && t->args[1]->op == Op::Const && (1ull << t->args[1]->imm) == S;
      if (!idx || !invariant(b)) continue;
      role[a->id] = 2;
      if (t != iv) role[t->id] = 2;
      base = b;
      return true;
    }
    return false;
  }

  // a lane operation the unit has (rotates also as shifts and or)
  bool laneOp(Inst* x) {
    bool fl = isVecFloat(lane);
    u32 bits = 8 * S, c = caps();
    bool cnt = x->args.n > 1 && x->args[1]->op == Op::Const && (u64)x->args[1]->imm < bits;
    switch (x->op) {
    case Op::Add: case Op::Sub: case Op::Neg: return !fl && x->ty == IT_W && (c & VC_ADD);
    case Op::Mul: return !fl && x->ty == IT_W && (c & VC_MUL);
    case Op::And: case Op::Or: case Op::Xor: case Op::Not: return !fl && x->ty == IT_W && (c & VC_LOGIC);
    // constant counts below the lane width, as the scalar code defines them
    case Op::Shl: return !fl && x->ty == IT_W && cnt && (c & VC_SHL);
    case Op::ShrL: return !fl && x->ty == IT_W && cnt && (c & VC_SHRL);
    case Op::ShrA: return !fl && x->ty == IT_W && cnt && (c & VC_SHRA);
    case Op::RotL: case Op::RotR:
      return !fl && x->ty == IT_W && x->imm == bits && x->args[1]->op == Op::Const &&
             ((c & VC_ROT) || (c & (VC_SHL | VC_SHRL | VC_LOGIC)) == (VC_SHL | VC_SHRL | VC_LOGIC));
    // narrow values extended at least to the lane width are the lanes themselves
    case Op::SExt: case Op::ZExt: return !fl && x->imm >= bits;
    case Op::FAdd: case Op::FSub: case Op::FNeg: return fl && x->ty == laneTy(lane) && (c & VC_FADD);
    case Op::FMul: return fl && x->ty == laneTy(lane) && (c & VC_FMUL);
    case Op::FDiv: return fl && x->ty == laneTy(lane) && (c & VC_FDIV);
    default: return false;
    }
  }
  bool laneValue(Inst* x) { return inLoop(x) && (role[x->id] == 1 || x->op == Op::Load); }
  bool operand(Inst* x) { return laneValue(x) || (invariant(x) && !role[x->id] && x != iv); }

  bool access(Inst* m) {
    bool st = m->op == Op::Store;
    Inst* v = st ? m->args[1] : m;
    u8 ty = v->ty;
    if (ty != IT_W && ty != IT_F32 && ty != IT_F64) return false;
    if (isFloatTy(ty) && m->size != (ty == IT_F32 ? 4 : 8)) return false;
    u8 lt = isFloatTy(ty) ? (ty == IT_F32 ? (u8)IT_VF32 : (u8)IT_VF64)
                          : m->size == 1 ? (u8)IT_V8 : m->size == 2 ? (u8)IT_V16 : m->size == 4 ? (u8)IT_V32 : (u8)IT_V64;
    if (lane != IT_VOID && lt != lane) return false;
    lane = lt;
    S = m->size;
    if (!U.caps[lane - IT_V8] || (S > M.wordBits / 8 && !isFloatTy(ty)) || (U.bytes && U.bytes < 2 * S)) return false;
    Mem a{m, nullptr, 0};
    if (!address(m->args[0], a.base, a.disp)) return false;
    mem.push(a);
    return true;
  }

  bool analyze(Block* h) {
    H = h;
    Inst* t = H->term();
    if (!t || t->op != Op::CondBr || H->preds.n != 2) return false;
    for (u32 k = 0; k < 2; k++) {
      Block* s = t->tgt[k];
      if (s->preds.n == 1 && s->succs.n == 1 && s->succs[0] == H && s != H) { B = s; X = t->tgt[1 - k]; }
    }
    if (!B || X == B || X == H) return false;
    u32 pb = H->preds[0] == B ? 0 : 1;
    if (H->preds[pb] != B) return false;
    P = H->preds[1 - pb];
    cmp = t->args[0];
    if ((cmp->op != Op::LtS && cmp->op != Op::LtU) || cmp->bb != H || t->tgt[0] != B) return false;
    for (Inst* x : H->insts) {
      if (x->dead || dbg(x) || x == cmp || x == t || x->op == Op::Const) continue;
      if (x->op != Op::Phi || iv) return false;
      iv = x;
    }
    if (!iv || iv->ty != IT_W || cmp->args[0] != iv || !invariant(cmp->args[1])) return false;
    n = cmp->args[1];
    i0 = iv->args[1 - pb];
    inc = iv->args[pb];
    // a 32-bit counter of a 64-bit target is extended after its increment;
    // the vector loop stays below n, so it never needs that
    Inst* step = inc;
    if ((inc->op == Op::SExt || inc->op == Op::ZExt) && inc->imm == 32 && M.wordBits == 64) step = inc->args[0];
    if (step->op != Op::Add || step->bb != B || step->args[0] != iv || step->args[1]->op != Op::Const || step->args[1]->imm != 1)
      return false;
    for (Inst* x : X->insts)
      if (!x->dead && x->op == Op::Phi) return false;
    role.resize(f->nextId);
    role.fill(0);
    role[inc->id] = role[step->id] = 3;
    // memory accesses first, they fix the lane type and the address nodes
    for (Inst* x : B->insts) {
      if (x->dead) continue;
      if (x->op == Op::Call || x->op == Op::Syscall || x->op == Op::Phi) return false;
      if ((x->op == Op::Load || x->op == Op::Store) && !access(x)) return false;
    }
    if (!mem.n) return false;
    for (Inst* x : B->insts) {
      if (x->dead || dbg(x) || constLike(x) || role[x->id] || x->op == Op::Load || x->op == Op::Store || x->op == Op::Br) continue;
      if (!laneOp(x)) return false;
      role[x->id] = 1;
    }
    // operands and users stay within their roles, nothing escapes the loop
    for (Block* b : {H, B})
      for (Inst* x : b->insts) {
        if (x->dead || dbg(x)) continue;
        for (Inst* u : x->users) {
          if (dbg(u)) continue;
          if (!inLoop(u) && !constLike(x)) return false;
          if (x == iv) { if (u != cmp && role[u->id] != 3 && role[u->id] != 2) return false; continue; }
          if (role[x->id] == 3) { if (u != iv && u != inc) return false; continue; }
          if (role[x->id] == 2) {
            bool addr = (u->op == Op::Load || u->op == Op::Store) && u->args[0] == x && (u->op == Op::Load || u->args[1] != x);
            if (!addr && role[u->id] != 2) return false;
          }
        }
        // lane values feed lane operations and stored values only
        if (role[x->id] == 1 || x->op == Op::Load)
          for (Inst* u : x->users)
            if (!dbg(u) && role[u->id] != 1 && !(u->op == Op::Store && u->args[1] == x && u->args[0] != x)) return false;
        if (role[x->id] == 1) {
          bool count = x->op == Op::Shl || x->op == Op::ShrL || x->op == Op::ShrA || x->op == Op::RotL || x->op == Op::RotR;
          for (u32 j = 0; j < (count ? 1u : x->args.n); j++)
            if (!operand(x->args[j])) return false;
        }
        if (x->op == Op::Store && !operand(x->args[1])) return false;
      }
    return true;
  }

  // --- transformation ---

  Inst* make(Block* b, Op op, u8 ty, Inst* a = nullptr, Inst* c = nullptr, Inst* d = nullptr) {
    Inst* i = M.A.make<Inst>();
    i->op = op;
    i->ty = ty;
    i->id = f->nextId++;
    i->bb = b;
    i->loc = loc;
    for (Inst* x : {a, c, d}) if (x) addArg(i, x);
    b->insts.push(i);
    return i;
  }
  Inst* k(Block* b, i64 v) { Inst* c = make(b, Op::Const, IT_W); c->imm = canonW(v, M.wordBits); return c; }
  Block* block() {
    Block* b = M.A.make<Block>();
    b->id = f->blocks.n;
    b->sealed = b->reachable = true;
    f->blocks.push(b);
    return b;
  }
  void edge(Block* a, Block* b) { a->succs.push(b); b->preds.push(a); }
  void br(Block* a, Block* t) { Inst* x = make(a, Op::Br, IT_VOID); x->tgt[0] = t; edge(a, t); }
  void condbr(Block* a, Inst* c, Block* t, Block* e) {
    Inst* x = make(a, Op::CondBr, IT_VOID, c);
    x->tgt[0] = t;
    x->tgt[1] = e;
    edge(a, t);
    edge(a, e);
  }
  // an invariant value in block b: constants, slots and globals of the loop are copied
  Inst* use(Inst* x, Block* b) {
    if (!inLoop(x)) return x;
    if (b == G && inG[x->id]) return inG[x->id];
    Inst* y = make(b, x->op, x->ty);
    y->imm = x->imm;
    if (b == G) inG[x->id] = y;
    return y;
  }
  Inst* splat(Inst* x) {
    if (!splats[x->id]) splats[x->id] = make(G, Op::VSplat, lane, use(x, G));
    return splats[x->id];
  }
  Inst* vec(Inst* x) { return laneValue(x) ? vmap[x->id] : splat(x); }
  u32 log2S() const { return S == 1 ? 0 : S == 2 ? 1 : S == 4 ? 2 : 3; }
  Inst* scaled(Block* b, Inst* idx) { return S == 1 ? idx : make(b, Op::Shl, IT_W, idx, k(b, log2S())); }
  // the address of m's element idx + off; in a body once per array
  Inst* addr(Block* b, const Mem& m, Inst* idx, i64 off = 0) {
    i64 disp = m.disp + off * (i64)S;
    if (!idx) {
      Inst* a = use(m.base, b);
      return disp ? make(b, Op::Add, IT_W, a, k(b, disp)) : a;
    }
    if (b != bodyB || idx != bodyIdx) { bodyB = b; bodyIdx = idx; bodyScaled = nullptr; bodyAddr.clear(); }
    for (const Mem& c : bodyAddr)
      if (c.base == m.base && c.disp == disp) return c.op;
    if (!bodyScaled) bodyScaled = scaled(b, idx);
    Inst* a = make(b, Op::Add, IT_W, use(m.base, b), bodyScaled);
    if (disp) a = make(b, Op::Add, IT_W, a, k(b, disp));
    bodyAddr.push(Mem{a, m.base, disp});
    return a;
  }
  const Mem* find(Inst* x) {
    for (const Mem& m : mem) if (m.op == x) return &m;
    fatal("internal: vectorizer access missing");
  }

  // store and access pairs: false if a dependence makes vectorizing wrong;
  // with emit, the runtime checks of overlaps and alignment
  bool checks(bool emit, Vec<Inst*>& unsafe) {
    Inst* span = nullptr;
    for (u32 s = 0; s < mem.n; s++) {
      if (mem[s].op->op != Op::Store) continue;
      for (u32 o = 0; o < mem.n; o++) {
        const Mem& q = mem[s], &p = mem[o];
        bool st = p.op->op == Op::Store, seen = false;
        if (o == s || (st && o < s)) continue;
        // one check per pair of distinct arrays
        for (u32 e = 0; e < o && !seen; e++)
          seen = e != s && mem[e].base == p.base && mem[e].disp == p.disp && (mem[e].op->op == Op::Store) == st;
        for (u32 e = 0; e < s && !seen; e++)
          seen = mem[e].op->op == Op::Store && mem[e].base == q.base && mem[e].disp == q.disp;
        if (seen) continue;
        if (q.base == p.base) {
          // a store ahead of a load of the same array feeds later elements
          if (q.disp == p.disp) continue;
          if (st || q.disp > p.disp) return false;
          continue;
        }
        if ((q.base->op == Op::Slot && p.base->op == Op::Slot) || !emit) continue;
        // unsafe if 0 < q - p < span, both ways for two stores
        if (!span) span = make(G, Op::Sub, IT_W, scaled(G, make(G, Op::Sub, IT_W, use(n, G), use(i0, G))), k(G, 1));
        Inst* qa = addr(G, q, nullptr), *pa = addr(G, p, nullptr);
        for (u32 dir = 0; dir < (st ? 2u : 1u); dir++) {
          Inst* d = dir ? make(G, Op::Sub, IT_W, pa, qa) : make(G, Op::Sub, IT_W, qa, pa);
          unsafe.push(make(G, Op::LtU, IT_W, make(G, Op::Sub, IT_W, d, k(G, 1)), span));
        }
      }
    }
    // the first vector of every array aligned; full vectors keep it so
    if (emit && U.align)
      for (const Mem& m : mem)
        unsafe.push(make(G, Op::Ne, IT_W, make(G, Op::And, IT_W, addr(G, m, use(i0, G)), k(G, U.align - 1)), k(G, 0)));
    return true;
  }

  bool feasible() {
    Vec<Inst*> none;
    if (!checks(false, none)) return false;
    // vector registers: the peak of lane values live in the body, the splats
    // live throughout, two for temporaries of the selected instructions
    Vec<u32> last;
    last.resize(f->nextId);
    last.fill(0);
    Vec<u8> inv;
    inv.resize(f->nextId);
    u32 splatsNeeded = 0, peak = 0, live = 0;
    for (u32 j = 0; j < B->insts.n; j++) {
      Inst* x = B->insts[j];
      if (x->dead || !(role[x->id] == 1 || x->op == Op::Store)) continue;
      bool count = x->op == Op::Shl || x->op == Op::ShrL || x->op == Op::ShrA || x->op == Op::RotL || x->op == Op::RotR;
      u32 first = x->op == Op::Store ? 1 : 0, end = count ? 1 : x->args.n;
      for (u32 a = first; a < end; a++) {
        Inst* y = x->args[a];
        if (laneValue(y)) last[y->id] = j;
        else if (!inv[y->id]) { inv[y->id] = 1; splatsNeeded++; }
      }
    }
    for (u32 j = 0; j < B->insts.n; j++) {
      Inst* x = B->insts[j];
      if (x->dead) continue;
      if (laneValue(x) && role[x->id] != 2) live++;
      if (live > peak) peak = live;
      for (Inst* y : x->args)
        if (laneValue(y) && last[y->id] == j) { live--; last[y->id] = ~0u; }
    }
    return peak + splatsNeeded + 2 <= U.regs;
  }

  // the vector form of lane operation x in block b
  Inst* laneInst(Block* b, Inst* x) {
    bool count = x->op == Op::Shl || x->op == Op::ShrL || x->op == Op::ShrA || x->op == Op::RotL || x->op == Op::RotR;
    Inst* a = vec(x->args[0]);
    if ((x->op == Op::RotL || x->op == Op::RotR) && !(caps() & VC_ROT)) {
      // x << l | x >> (bits - l), the generic rotate
      u32 bits = 8 * S, l = (u32)x->args[1]->imm & (bits - 1);
      if (x->op == Op::RotR) l = (bits - l) & (bits - 1);
      if (!l) return a;
      Inst* hi = make(b, Op::Shl, lane, a, k(b, l));
      Inst* lo = make(b, Op::ShrL, lane, a, k(b, bits - l));
      return make(b, Op::Or, lane, hi, lo);
    }
    Inst* c = x->args.n < 2 ? nullptr : count ? use(x->args[1], b) : vec(x->args[1]);
    Inst* v = make(b, x->op, lane, a, c);
    v->imm = x->imm;
    return v;
  }

  // one vector of the body for elements idx + off of vl lanes
  void body(Block* b, Inst* idx, i64 off, Inst* vl) {
    for (Inst* x : B->insts) {
      if (x->dead) continue;
      if (x->op == Op::Load) {
        Inst* v = make(b, Op::VLoad, lane, addr(b, *find(x), idx, off), vl);
        v->size = (u8)S;
        vmap[x->id] = v;
      } else if (x->op == Op::Store) {
        Inst* st = make(b, Op::VStore, IT_VOID, addr(b, *find(x), idx, off), vec(x->args[1]), vl);
        st->size = (u8)S;
      } else if (role[x->id] == 1) {
        vmap[x->id] = x->op == Op::SExt || x->op == Op::ZExt ? vec(x->args[0]) : laneInst(b, x);
      }
    }
  }

  // whether elements i .. i + count - 1 exist, as the scalar loop counts
  Inst* fits(Block* b, Inst* i, u32 count) {
    if (!count) return make(b, cmp->op, IT_W, i, use(n, b));
    return make(b, cmp->op == Op::LtS ? Op::LeS : Op::LeU, IT_W, make(b, Op::Add, IT_W, i, k(b, count)), use(n, b));
  }

  // a rotated loop of copies full vectors per step, or of one partial vector
  // per step (copies 0): cur tests the first step; afterwards cur is the
  // exit and i the index there
  void loop(Block*& cur, Inst*& i, u32 copies) {
    u32 lanes = U.bytes / S;
    Block* b = block(), *exit = block();
    condbr(cur, fits(cur, i, copies * lanes), b, exit);
    Inst* vi = make(b, Op::Phi, IT_W);
    Inst* vl;
    if (copies) {
      vl = k(b, lanes);
      for (u32 j = 0; j < copies; j++) body(b, vi, (i64)j * lanes, vl);
    } else {
      vl = make(b, Op::VLen, IT_W, make(b, Op::Sub, IT_W, use(n, b), vi));
      vl->imm = S;
      body(b, vi, 0, vl);
    }
    Inst* vi1 = make(b, Op::Add, IT_W, vi, copies ? k(b, copies * lanes) : vl);
    condbr(b, fits(b, vi1, copies * lanes), b, exit);
    addArg(vi, i);
    addArg(vi, vi1);
    Inst* e = make(exit, Op::Phi, IT_W);
    addArg(e, i);
    addArg(e, vi1);
    cur = exit;
    i = e;
  }

  void transform() {
    loc = H->term()->loc;
    vmap.resize(f->nextId);
    splats.resize(f->nextId);
    inG.resize(f->nextId);
    G = block();
    Vec<Inst*> unsafe;
    checks(true, unsafe);
    Block* cur = block(), *start = cur;
    Inst* i = use(i0, G);
    // scalable: partial vectors per step; fixed width: four vectors per step,
    // then one, then a partial vector (AVX-512 masks) or the scalar loop
    if (!U.bytes) {
      loop(cur, i, 0);
    } else {
      loop(cur, i, 4);
      loop(cur, i, 1);
      if (U.partial) {
        Block* t = block(), *exit = block();
        condbr(cur, fits(cur, i, 0), t, exit);
        Inst* vl = make(t, Op::VLen, IT_W, make(t, Op::Sub, IT_W, use(n, t), i));
        vl->imm = S;
        body(t, i, 0, vl);
        br(t, exit);
        cur = exit;
      }
    }
    if (U.done) make(cur, Op::VDone, IT_VOID);
    Block* after = U.partial ? X : H;
    br(cur, after);

    // the guard enters the vector loops, or the scalar one if a check fails
    Inst* pt = P->term();
    for (u32 j = 0; j < 2; j++) if (pt->tgt[j] == H) pt->tgt[j] = G;
    for (Block*& s : P->succs) if (s == H) s = G;
    G->preds.push(P);
    for (Block*& p : H->preds) if (p == P) p = G;
    G->succs.push(H);
    Inst* any = nullptr;
    for (Inst* u : unsafe) any = any ? make(G, Op::Or, IT_W, any, u) : u;
    if (any) {
      Inst* gb = make(G, Op::CondBr, IT_VOID, any);
      gb->tgt[0] = H;
      gb->tgt[1] = start;
      G->succs.push(start);
      start->preds.push(G);
    } else {
      removeEdge(G, H);
      br(G, start);
    }
    // the scalar remainder continues from the vector loops' index
    if (!U.partial) addArg(iv, i);
  }
};

} // namespace

void vectorize(IRModule& m, IRFunc* f) {
  if (!(m.features & FT_VEC) || !m.vec.regs) return;
  Vec<Block*> heads;
  for (Block* b : f->blocks) heads.push(b);
  bool any = false;
  for (Block* h : heads) {
    Vectorizer v(m, f);
    if (v.analyze(h) && v.feasible()) { v.transform(); any = true; }
  }
  if (any) irCleanup(f);
}
