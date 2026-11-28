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
// needs aligned accesses and an array is not aligned. Search loops that
// leave on lane conditions get a vector loop ahead of them (EarlyExit).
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
      if (isCall(x->op) || x->op == Op::Syscall || x->op == Op::Phi) return false;
      if ((x->op == Op::Load || x->op == Op::Store) && (x->vol || !access(x))) return false;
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

// A search loop whose iterations leave on conditions, like
//   while a[i] != 0 && a[i] == b[i] { i += 1 }
// a chain of blocks that each exit on a condition, with loads of base +
// i * S, lane operations, equality compares and bounds i < n: a vector loop
// goes ahead of it while every lane of every condition continues; at a
// lane that stops, the original loop runs from that lane's index and
// leaves; where a vector is not safe it runs one iteration and returns.
// The original loop also runs the first iteration, so all loads of the
// previous index happened (or were read by a vector): vector loads within
// the page of that element cannot fault where the scalar loop does not.
// Lanes past the exit only read memory of a page already read. Partial
// units with first-faulting loads (SVE ldff1, RVV vle*ff) need that only
// for the first lane; the vector covers the lanes all loads read.
struct EarlyExit {
  IRModule& M;
  IRFunc* f;
  const VecUnit& U;
  Block *H = nullptr, *L = nullptr, *P = nullptr;
  Vec<Block*> chain;
  Vec<u8> in;
  Inst *iv = nullptr, *inc = nullptr, *bound = nullptr;
  u32 S = 0;
  u8 lane = IT_VOID;
  Vec<u8> role;  // 1 lane value, 2 address, 3 increment, 4 bound compare
  struct Mem { Inst* op; Inst* base; i64 disp; };
  Vec<Mem> mem;
  Vec<Inst*> vmap, splats, inP;
  static const u32 PAGE = 4096;  // the smallest page of every target

  bool ff;  // first-faulting loads: lane 0 safe is enough
  EarlyExit(IRModule& m, IRFunc* fn) : M(m), f(fn), U(m.vec), ff(m.vec.partial && m.vec.ff) {}

  static bool isC(Inst* x) { return x->op == Op::Const; }
  bool inLoop(Inst* x) { return x->bb->id < in.n && in[x->bb->id]; }
  static bool constLike(Inst* x) { return x->op == Op::Const || x->op == Op::Slot || x->op == Op::Global; }
  bool invariant(Inst* x) { return !inLoop(x) || constLike(x); }
  u32 caps() const { return U.caps[lane - IT_V8]; }

  bool address(Inst* a, Inst*& base, i64& disp) {
    disp = 0;
    while (a->op == Op::Add && isC(a->args[1]) && inLoop(a)) { disp += a->args[1]->imm; role[a->id] = 2; a = a->args[0]; }
    if (a->op != Op::Add || !inLoop(a)) return false;
    for (u32 k = 0; k < 2; k++) {
      Inst* t = a->args[k], *b = a->args[1 - k];
      bool idx = S == 1 ? t == iv : t->op == Op::Shl && t->args[0] == iv && isC(t->args[1]) && (1ull << t->args[1]->imm) == S;
      if (!idx || !invariant(b)) continue;
      role[a->id] = 2;
      if (t != iv) role[t->id] = 2;
      base = b;
      return true;
    }
    return false;
  }

  bool laneOp(Inst* x) {
    u32 c = caps();
    switch (x->op) {
    case Op::Add: case Op::Sub: case Op::Neg: return x->ty == IT_W && (c & VC_ADD);
    case Op::And: case Op::Or: case Op::Xor: case Op::Not: return x->ty == IT_W && (c & VC_LOGIC);
    case Op::Eq: case Op::Ne: return (c & VC_CMP) && (c & VC_LOGIC);
    case Op::SExt: case Op::ZExt: return x->imm >= 8 * S;
    default: return false;
    }
  }
  bool laneValue(Inst* x) { return inLoop(x) && (role[x->id] == 1 || x->op == Op::Load); }
  bool operand(Inst* x) { return laneValue(x) || (invariant(x) && !role[x->id] && x != iv); }

  bool analyze(Block* h) {
    H = h;
    for (u32 k = 0; k < f->blocks.n; k++) f->blocks[k]->id = k;
    if (H->preds.n != 2 || U.align || (!ff && !U.bytes)) return false;
    // the loop: blocks reaching the latch without passing H
    for (u32 k = 0; k < 2; k++) {
      Block* p = H->preds[k];
      in.resize(f->blocks.n);
      in.fill(0);
      in[H->id] = 1;
      Vec<Block*> work;
      work.push(p);
      in[p->id] = 1;
      bool entry = false;
      while (work.n) {
        Block* b = work.back();
        work.pop();
        if (b == f->blocks[0]) entry = true;
        for (Block* q : b->preds) if (!in[q->id]) { in[q->id] = 1; work.push(q); }
      }
      if (!entry) { L = p; P = H->preds[1 - k]; break; }
    }
    if (!L || in[P->id]) return false;
    // a chain from H to L, each block leaving the loop or going on
    for (Block* b = H;;) {
      if (chain.n > 8) return false;
      chain.push(b);
      Inst* t = b->term();
      if (!t) return false;
      if (b == L) { if (t->op != Op::Br || t->tgt[0] != H) return false; break; }
      if (t->op != Op::CondBr) return false;
      u32 k = in[t->tgt[0]->id] ? 0 : 1;
      Block* next = t->tgt[k];
      if (!in[next->id] || in[t->tgt[1 - k]->id] || next == H || next->preds.n != 1) return false;
      b = next;
    }
    u32 nloop = 0;
    for (u8 x : in) nloop += x;
    if (nloop != chain.n) return false;
    for (Inst* x : H->insts) {
      if (x->dead || x->op != Op::Phi) continue;
      if (iv || x->ty != IT_W) return false;
      iv = x;
    }
    if (!iv) return false;
    u32 pl = H->preds[0] == L ? 0 : 1;
    inc = iv->args[pl];
    if (inc->op != Op::Add || inc->args[0] != iv || !isC(inc->args[1]) || inc->args[1]->imm != 1 || !inLoop(inc)) return false;
    role.resize(f->nextId);
    role.fill(0);
    role[inc->id] = 3;
    // loads fix the lane size
    for (Block* b : chain)
      for (Inst* x : b->insts) {
        if (x->dead) continue;
        if (x->op == Op::Phi && x != iv) return false;
        if (x->op == Op::Store || isCall(x->op) || x->op == Op::Syscall || x->op == Op::VLoad || x->op == Op::VStore) return false;
        if (x->op != Op::Load) continue;
        if (x->vol) return false;
        if (x->ty != IT_W || x->size > M.wordBits / 8 || (S && x->size != S)) return false;
        S = x->size;
        lane = S == 1 ? (u8)IT_V8 : S == 2 ? (u8)IT_V16 : S == 4 ? (u8)IT_V32 : (u8)IT_V64;
        if ((U.bytes && U.bytes < 2 * S) || !(caps() & VC_CMP)) return false;
        Mem a{x, nullptr, 0};
        if (!address(x->args[0], a.base, a.disp)) return false;
        mem.push(a);
      }
    if (!mem.n) return false;
    for (Block* b : chain)
      for (Inst* x : b->insts) {
        if (x->dead || x == iv || role[x->id] || x->op == Op::DbgValue || constLike(x) || x->op == Op::Load) continue;
        if (x == b->term()) continue;
        // i < n against an invariant n: a bound, checked for the whole vector
        // first-faulting units take the lanes below one bound
        if ((x->op == Op::LtS || x->op == Op::LtU) && x->args[0] == iv && invariant(x->args[1])) {
          if (ff && bound) return false;
          bound = x;
          role[x->id] = 4;
          continue;
        }
        if (!laneOp(x)) return false;
        role[x->id] = 1;
      }
    // operands within roles; conditions are compares or bounds
    for (Block* b : chain)
      for (Inst* x : b->insts) {
        if (x->dead || x->op == Op::DbgValue) continue;
        if (role[x->id] == 1)
          for (Inst* a : x->args) if (!operand(a)) return false;
        for (Inst* u : x->users) {
          if (u->op == Op::DbgValue || !inLoop(u)) continue;
          if (x == iv) { if (u != inc && role[u->id] != 2 && role[u->id] != 4) return false; continue; }
          if (role[x->id] == 2 && u->op != Op::Load && role[u->id] != 2) return false;
          if ((role[x->id] == 1 || x->op == Op::Load) && role[u->id] != 1 && u->op != Op::CondBr) return false;
          if (role[x->id] == 4 && u->op != Op::CondBr) return false;
        }
        if (x->op == Op::CondBr) {
          Inst* c = x->args[0];
          if (!inLoop(c) || (role[c->id] != 4 && !((c->op == Op::Eq || c->op == Op::Ne) && role[c->id] == 1))) return false;
        }
      }
    // vector registers: the peak of lane values live in body order (the
    // loads first with first-faulting loads), the splats throughout, the continue
    // mask and two temporaries
    Vec<Inst*> order;
    for (u32 pass = ff ? 0 : 1; pass < 2; pass++)
      for (Block* b : chain)
        for (Inst* x : b->insts)
          if (!x->dead && x->op != Op::DbgValue && (!ff || (x->op == Op::Load) == !pass)) order.push(x);
    Vec<u32> last;
    last.resize(f->nextId);
    Vec<u8> inv;
    inv.resize(f->nextId);
    u32 nsplat = 0, live = 0, peak = 0;
    for (u32 j = 0; j < order.n; j++)
      for (Inst* y : order[j]->args) {
        if (laneValue(y)) last[y->id] = j;
        else if (role[order[j]->id] == 1 && !inv[y->id]) { inv[y->id] = 1; nsplat++; }
      }
    for (u32 j = 0; j < order.n; j++) {
      Inst* x = order[j];
      if (laneValue(x)) live++;
      if (live > peak) peak = live;
      for (Inst* y : x->args)
        if (laneValue(y) && last[y->id] == j) { live--; last[y->id] = ~0u; }
    }
    return peak + nsplat + 3 <= U.regs && !recentlyStored();
  }

  // the slot or global an address points into, else its base
  static Inst* root(Inst* a, bool& object) {
    for (u32 d = 0; d < 16 && a->op == Op::Add; d++) {
      if (a->args[1]->op == Op::Slot || a->args[1]->op == Op::Global) { a = a->args[1]; break; }
      a = a->args[0];
    }
    object = a->op == Op::Slot || a->op == Op::Global;
    return a;
  }
  // A store narrower than a vector into an array the loop reads, among the
  // instructions just before the loop (on its dominator path): its data is
  // likely still in the store buffer, and a vector load spanning several
  // such stores cannot take it from there (no store to load forwarding) but
  // waits for them, while each scalar load lies within one store.
  bool recentlyStored() {
    const u32 WINDOW = 256;
    Vec<Block*> rpo;
    Vec<i32> order, idom;
    dominatorTree(f, rpo, order, idom);
    u32 seen = 0;
    for (Block* b = P;; b = f->blocks[(u32)idom[b->id]]) {
      for (u32 j = b->insts.n; j-- > 0 && seen < WINDOW;) {
        Inst* s = b->insts[j];
        if (s->dead || s->op == Op::DbgValue) continue;
        seen++;
        if ((s->op != Op::Store && s->op != Op::VStore) || (s->op == Op::Store && s->size >= (U.bytes ? U.bytes : 16u))) continue;
        bool so, mo;
        Inst* rs = root(s->args[0], so);
        for (const Mem& m : mem) {
          Inst* rm = root(m.base, mo);
          if (rs == rm || (so && mo && rs->op == rm->op && rs->imm == rm->imm)) return true;
        }
      }
      if (seen >= WINDOW || !b->id || idom[b->id] < 0) return false;
    }
  }

  // --- transformation ---

  Inst* make(Block* b, Op op, u8 ty, Inst* a = nullptr, Inst* c = nullptr) {
    Inst* i = M.A.make<Inst>();
    i->op = op;
    i->ty = ty;
    i->id = f->nextId++;
    i->bb = b;
    i->loc = H->term()->loc;
    for (Inst* x : {a, c}) if (x) addArg(i, x);
    // before P's terminator, at the end elsewhere
    if (b == P) b->insts.insert(b->insts.n - 1, i);
    else b->insts.push(i);
    return i;
  }
  Inst* k(Block* b, i64 v) { Inst* c = make(b, Op::Const, IT_W); c->imm = canonW(v, M.wordBits); return c; }
  Block* blockAfter(Block* after) {
    Block* b = M.A.make<Block>();
    b->sealed = b->reachable = true;
    u32 at = 0;
    while (f->blocks[at] != after) at++;
    f->blocks.insert(at + 1, b);
    return b;
  }
  void edge(Block* a, Block* b) { a->succs.push(b); b->preds.push(a); }
  void condbr(Block* a, Inst* c, Block* t, Block* e) {
    Inst* x = make(a, Op::CondBr, IT_VOID, c);
    x->tgt[0] = t;
    x->tgt[1] = e;
    edge(a, t);
    edge(a, e);
  }
  // an invariant in P: constants, slots and globals of the loop are copied
  Inst* inv(Inst* x) {
    if (!inLoop(x)) return x;
    if (inP[x->id]) return inP[x->id];
    Inst* y = make(P, x->op, x->ty);
    y->imm = x->imm;
    return inP[x->id] = y;
  }
  Inst* vec(Inst* x) {
    if (laneValue(x)) return vmap[x->id];
    if (!splats[x->id]) splats[x->id] = make(P, Op::VSplat, lane, inv(x));
    return splats[x->id];
  }
  Inst* elem(Block* b, const Mem& m, Inst* idx) {
    Inst* s = S == 1 ? idx : make(b, Op::Shl, IT_W, idx, k(b, S == 2 ? 1 : S == 4 ? 2 : 3));
    Inst* a = make(b, Op::Add, IT_W, inv(m.base), s);
    return m.disp ? make(b, Op::Add, IT_W, a, k(b, m.disp)) : a;
  }

  void transform() {
    // first-faulting units check one lane, the vector holds the lanes all loads read
    u32 lanes = ff ? 1 : U.bytes / S;
    vmap.resize(f->nextId);
    splats.resize(f->nextId);
    inP.resize(f->nextId);
    Block* V = blockAfter(L);
    // the latch goes to the vector loop
    removeEdge(L, H);
    L->term()->tgt[0] = V;
    edge(L, V);
    Inst* vi = make(V, Op::Phi, IT_W);
    addArg(vi, inc);
    // a branch per check: bounds i < n of all lanes, then every array's
    // vector within the page of the previous element, else the scalar step
    Block* cur = V;
    auto check = [&](Inst* ok) {
      Block* next = blockAfter(cur);
      condbr(cur, ok, next, H);
      addArg(iv, vi);
      cur = next;
    };
    for (Block* b : chain) {
      Inst* t = b->term();
      if (t->op != Op::CondBr || role[t->args[0]->id] != 4) continue;
      Inst* c = t->args[0];
      if (!in[t->tgt[0]->id]) fatal("internal: early exit bound on false");
      Op le = c->op == Op::LtS ? Op::LeS : Op::LeU;
      check(make(cur, le, IT_W, make(cur, Op::Add, IT_W, vi, k(cur, lanes)), inv(c->args[1])));
    }
    for (u32 j = 0; j < mem.n; j++) {
      // the first lane of a load in H is what the scalar loop loads next
      if (ff && mem[j].op->bb == H) continue;
      bool seen = false;
      for (u32 e = 0; e < j; e++) seen |= mem[e].base == mem[j].base && mem[e].disp == mem[j].disp;
      if (seen) continue;
      Inst* prev = make(cur, Op::Sub, IT_W, vi, k(cur, 1));
      Inst* low = make(cur, Op::And, IT_W, elem(cur, mem[j], prev), k(cur, PAGE - 1));
      check(make(cur, Op::LeU, IT_W, low, k(cur, (i64)PAGE - (i64)(lanes + 1) * S)));
    }
    // the body continues in the last check's block
    Block* VB = cur;
    Inst* got = nullptr;
    Inst* all = body(VB, vi, got);
    Inst* go = make(VB, Op::VAll, IT_W, all);
    Inst* vn = make(VB, Op::Add, IT_W, vi, got ? got : k(VB, lanes));
    addArg(vi, vn);
    // a lane that stops: the scalar step at its index leaves the loop, as
    // every lane before it continues on all conditions (no stores); the
    // mask is computed again there, vector values stay in their block
    Block* VX = blockAfter(VB);
    condbr(VB, go, V, VX);
    Inst* at = make(VX, Op::Add, IT_W, vi, make(VX, Op::VFirst, IT_W, body(VX, vi, got)));
    Inst* j = make(VX, Op::Br, IT_VOID);
    j->tgt[0] = H;
    edge(VX, H);
    addArg(iv, at);
    // units that end vector code (vzeroupper) do so where the loop leaves
    if (U.done)
      for (Block* b : chain) {
        Inst* t = b->term();
        for (u32 e = 0; t->op == Op::CondBr && e < 2; e++)
          if (!in[t->tgt[e]->id]) splitExit(b, e);
      }
  }
  // a block with VDone on b's exit edge to its target e
  void splitExit(Block* b, u32 e) {
    Inst* t = b->term();
    Block* out = t->tgt[e], *x = M.A.make<Block>();
    x->sealed = x->reachable = true;
    u32 at = 0;
    while (f->blocks[at] != out) at++;
    f->blocks.insert(at, x);
    make(x, Op::VDone, IT_VOID);
    Inst* j = make(x, Op::Br, IT_VOID);
    j->tgt[0] = out;
    t->tgt[e] = x;
    for (Block*& s : b->succs) if (s == out) { s = x; break; }
    for (Block*& p : out->preds) if (p == b) { p = x; break; }
    x->preds.push(b);
    x->succs.push(out);
  }

  // the vector body in block b for elements idx..: loads, lane operations,
  // and the and of the conditions' continue masks. First-faulting units load first
  // (first-faulting, the lanes below the bound), then work on the lanes all
  // loads read: their number is got
  Inst* body(Block* VB, Inst* vi, Inst*& got) {
    bool part = ff;
    Inst* vl;
    if (part) {
      Inst* rem = bound ? make(VB, Op::Sub, IT_W, inv(bound->args[1]), vi) : k(VB, (i64)1 << 30);
      vl = make(VB, Op::VLen, IT_W, rem);
      vl->imm = S;
    } else {
      vl = k(VB, U.bytes / S);
    }
    Inst* all = nullptr;
    for (u32 pass = part ? 0 : 1; pass < 2; pass++) {
      if (part && pass == 1) {
        Inst* n = make(VB, Op::VLoaded, IT_W, vl);
        n->imm = S;
        got = make(VB, Op::VLen, IT_W, n);
        got->imm = S;
      }
      for (Block* b : chain)
        for (Inst* x : b->insts) {
          if (x->dead) continue;
          if (x->op == Op::Load) {
            if (part && pass) continue;
            bool seen = false;
            for (const Mem& m : mem)
              if (m.op == x) {
                Inst* v = make(VB, Op::VLoad, lane, elem(VB, m, vi), vl);
                v->size = (u8)S;
                v->aux = part;
                vmap[x->id] = v;
                seen = true;
              }
            if (!seen) fatal("internal: early exit load missing");
          } else if (!pass) {
            continue;
          } else if (role[x->id] == 1) {
            if (x->op == Op::SExt || x->op == Op::ZExt) { vmap[x->id] = vec(x->args[0]); continue; }
            if (x->op == Op::Eq || x->op == Op::Ne) {
              Inst* e = make(VB, Op::Eq, lane, vec(x->args[0]), vec(x->args[1]));
              vmap[x->id] = x->op == Op::Ne ? make(VB, Op::Not, lane, e) : e;
              continue;
            }
            vmap[x->id] = make(VB, x->op, lane, vec(x->args[0]), x->args.n > 1 ? vec(x->args[1]) : nullptr);
          } else if (x->op == Op::CondBr) {
            Inst* c = x->args[0];
            bool onTrue = in[x->tgt[0]->id];
            if (role[c->id] == 4) continue;
            Inst* m = onTrue ? vmap[c->id] : make(VB, Op::Not, lane, vmap[c->id]);
            all = all ? make(VB, Op::And, lane, all, m) : m;
          }
        }
    }
    return all;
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
  // search loops on units with lane compares
  bool cmp = false;
  for (u32 c : m.vec.caps) cmp |= (c & VC_CMP) != 0;
  if (cmp) {
    heads.clear();
    for (Block* b : f->blocks) heads.push(b);
    for (Block* h : heads) {
      EarlyExit e(m, f);
      if (e.analyze(h)) { e.transform(); any = true; }
    }
  }
  if (any) irCleanup(f);
}
