// rivr - spill code after the register allocation: its slots, redundant and dead moves
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/spill.h"
#include "codegen/cfg.h"
#include "codegen/frame.h"
#include "codegen/target.h"

namespace {
const u32 NONE = ~0u;

// load r, [s]; op r, r, x; store [s], r at these places of block b
struct Rmw {
  u32 b, load, op, store;
};

// What an instruction does to the partition Values, on its cells
enum EventKind : u8 { EV_RESET,
                      EV_LOAD,   // register a from slot b
                      EV_STORE,  // slot a from register b
                      EV_LEAVE,  // slot a gets another value
                      EV_COPY,   // register a from register b
                      EV_COPY8,  // the same of 8 bytes at most
                      EV_KILL,   // register a gets another value
                      EV_CLOBBER };
struct Event {
  u32 at, a, b;  // at: the instruction's place in its block
  EventKind kind;
};

// Which spill slots and registers hold the same value: a partition, met over
// the predecessors (Kildall, "A Unified Approach to Global Program
// Optimization", POPL 1973). A class has slots of one size and the registers
// equal to them in that size, its name is the first slot; registers without a
// slot are in none.
struct Values {
  const MFunc& f;
  Target& T;
  u32 first, ns, n;
  u32 ix[NPHYS];     // the registers' cells; of those spill code does not move the last, always in none
  Vec<u32> regs;     // the registers spill code moves
  Vec<u32> clobber;  // the cells a call writes
  Vec<u32> rep;      // the slots' classes, then the registers'
  Vec<u32> head, next, was, uses, defs;

  Values(const MFunc& f, Target& T, u32 first) : f(f), T(T), first(first), ns(f.slots.n - first), n(ns) {
    RegSet moved;
    u32 cd, cs;
    for (const MBlock& b : f.blocks)
      for (const MInst& m : b.insts)
        if (!(m.flags & MF_DBG) && m.op != OP_ASM) {
          if (slotOf(f, m, first) >= 0)
            for (u32 k = 0; k < (u32)m.nd + m.nu; k++)
              moved.set(m.r[k]);
          else if (T.isCopy(m, cd, cs))
            moved.set(cd);
        }
    for (u32 r = 0; r < NPHYS; r++)
      if (moved.has(r)) {
        ix[r] = n++;
        regs.push(r);
      }
    for (u32 r = 0; r < NPHYS; r++)
      if (!moved.has(r))
        ix[r] = n;
    rep.resize(++n);
    head.resize(ns);
    next.resize(ns);
    for (u32 r : regs) {
      auto lost = [&](u32 q) { return !f.callPreserved.has(q) && (!T.ri.calleeSaved.has(q) || T.ri.vecClobbered.has(q)); };
      bool c = lost(r);
      for (u32 a : T.ri.alias[r])
        c |= lost(a);
      if (c)
        clobber.push(ix[r]);
    }
  }
  void reset() {
    for (u32 e = 0; e < n; e++)
      rep[e] = e < ns ? e : NONE;
  }
  bool same(u32 r, u32 s) const { return rep[ix[r]] == rep[s]; }
  // slot s gets another value
  void leave(u32 s) {
    u32 to = NONE;
    if (rep[s] == s)
      for (u32 e = s + 1; e < n; e++)
        if (rep[e] == s) {
          if (to == NONE && e < ns)
            to = e;
          rep[e] = to;
        }
    rep[s] = s;
  }
  void store(u32 s, u32 r) {
    if (rep[r] == rep[s])
      return;
    leave(s);
    u32 c = rep[r];
    if (c != NONE && (f.slots[first + c].size != f.slots[first + s].size ||
                      f.slots[first + c].scalable != f.slots[first + s].scalable))
      c = NONE;
    if (c == NONE)
      rep[r] = s;
    else if (c < s)
      rep[s] = c;
    else
      for (u32 e = s; e < n; e++)
        if (rep[e] == c)
          rep[e] = s;
  }
  // the events of instruction m at place at, a spill load or store the first
  void decode(const MInst& m, u32 at, Vec<Event>& ev) {
    if (m.flags & MF_DBG)
      return;
    auto kill = [&](u32 r, u32 but) {
      if (ix[r] != n - 1 && ix[r] != but)
        ev.push(Event{at, ix[r], 0, EV_KILL});
      for (u32 a : T.ri.alias[r])
        if (ix[a] != n - 1 && ix[a] != but)
          ev.push(Event{at, ix[a], 0, EV_KILL});
    };
    if (m.op == OP_ASM) {
      ev.push(Event{at, 0, 0, EV_RESET});
      return;
    }
    i32 s = slotOf(f, m, first);
    if (s >= 0) {
      s -= (i32)first;
      if (isSpillLoad(m)) {
        ev.push(Event{at, ix[m.r[0]], (u32)s, EV_LOAD});
        kill(m.r[0], ix[m.r[0]]);
        return;
      }
      i32 r = spillStoreReg(m);
      if (r >= 0) {
        ev.push(Event{at, (u32)s, ix[r], EV_STORE});
        return;
      }
      SchedInfo si;
      T.schedInfo(m, si);
      if (!si.load || si.store)
        ev.push(Event{at, (u32)s, 0, EV_LEAVE});
    }
    u32 cd, cs, to = NONE;
    if (!m.pred && T.isCopy(m, cd, cs) && cd < NPHYS && cs < NPHYS && ix[cd] != n - 1 && T.ri.cls[cd] == T.ri.cls[cs] &&
        !T.ri.overlaps(cd, cs)) {
      u8 c = T.ri.cls[cd];
      bool plain = !m.aux && !m.imm, all = c == RC_INT ? plain : T.fullCopy(m);
      if (all || (plain && c == RC_FP)) {
        to = ix[cd];
        ev.push(Event{at, to, ix[cs], all ? EV_COPY : EV_COPY8});
      }
    }
    InstOpsView ov = instOperandsView(T, f, m, uses, defs);
    RegSet kept = ov.clobber ? (f.callKnown ? callPreservedOf(f, m, T.ri.directCall) : f.callPreserved) : RegSet{};
    if (ov.clobber) {
      bool diff = false;
      for (u32 w = 0; w < countof(kept.w); w++)
        diff |= kept.w[w] != f.callPreserved.w[w];
      if (!diff)
        ev.push(Event{at, 0, 0, EV_CLOBBER});
      else
        for (u32 r : regs) {
          auto lost = [&](u32 q) { return !kept.has(q) && (!T.ri.calleeSaved.has(q) || T.ri.vecClobbered.has(q)); };
          bool c = lost(r);
          for (u32 a : T.ri.alias[r])
            c |= lost(a);
          if (c)
            ev.push(Event{at, ix[r], 0, EV_KILL});
        }
    }
    for (u32 j = 0; j < ov.dn; j++)
      if (ov.dp[j] < NPHYS && !(ov.clobber && kept.has(ov.dp[j])))
        kill(ov.dp[j], to);
  }
  void step(const Event& e) {
    switch (e.kind) {
    case EV_RESET: reset(); break;
    case EV_STORE: store(e.a, e.b); break;
    case EV_LEAVE: leave(e.a); break;
    case EV_LOAD:
    case EV_COPY: rep[e.a] = rep[e.b]; break;
    case EV_COPY8: rep[e.a] = rep[e.b] != NONE && f.slots[first + rep[e.b]].size <= 8 ? rep[e.b] : NONE; break;
    case EV_KILL: rep[e.a] = NONE; break;
    case EV_CLOBBER:
      for (u32 c : clobber)
        rep[c] = NONE;
    }
  }
  // what holds here and in b
  void meet(const u32* b) {
    bool eq = true;
    for (u32 e = 0; e < n; e++)
      eq &= rep[e] == b[e];
    if (eq)
      return;
    was.resize(n);
    for (u32 e = 0; e < n; e++)
      was[e] = rep[e];
    for (u32 s = 0; s < ns; s++)
      head[s] = NONE;
    for (u32 e = 0; e < n; e++) {
      u32 a = was[e], t = NONE;
      if (a != NONE && b[e] != NONE)
        for (t = head[a]; t != NONE && b[t] != b[e];)
          t = next[t];
      if (t == NONE && e < ns) {
        t = e;
        next[e] = head[a];
        head[a] = e;
      }
      rep[e] = t;
    }
  }
};

struct Spills {
  MFunc& f;
  Target& T;
  u32 first;
  Values v;
  u32 nb, ns;
  const Preds& preds;
  const DomTree& dom;
  Vec<u8> open, vis;  // left out of its middle; out known
  Vec<u32> out;       // the classes at each block's end
  Vec<Event> events;  // of each block from evAt on
  Vec<u32> evAt;
  Vec<u64> gen, kill, lin, lout;
  u32 W = 0;

  static bool hasTrap(const Vec<MInst>& v) {
    for (const MInst& m : v)
      if (!(m.flags & MF_DBG) && (m.flags & MF_TRAP))
        return true;
    return false;
  }

  Spills(MFunc& f, Target& T, u32 first) : f(f), T(T), first(first), v(f, T, first), nb(f.blocks.n), ns(v.ns), preds(blockPreds(f)), dom(blockDominators(f)) {
    open.resize(nb);
    for (u32 b = 0; b < nb; b++)
      open[b] = f.blocks[b].ehPad >= 0 || sideJump(T, f.blocks[b].insts) != f.blocks[b].insts.n || hasTrap(f.blocks[b].insts);
  }

  void decode() {
    for (const MBlock& b : f.blocks) {
      evAt.push(events.n);
      for (u32 k = 0; k < b.insts.n; k++)
        v.decode(b.insts[k], k, events);
    }
    evAt.push(events.n);
  }

  u32* outOf(u32 b) { return out.p + (size_t)b * v.n; }

  // the classes at b's start, of the known predecessors only while solving
  void enter(u32 b, bool solving) {
    v.reset();
    if (!b || f.blocks[b].isEhPad || !out.n)
      return;
    bool one = false;
    for (u32 p : preds[b]) {
      if (!vis[p]) {
        if (solving)
          continue;
        v.reset();
        return;
      }
      if (one)
        v.meet(outOf(p));
      else
        memcpy(v.rep.p, outOf(p), v.n * sizeof(u32));
      one = true;
    }
  }

  RIVR_NOINLINE void solve() {
    out.resize(nb * v.n);
    vis.assign(nb, 0);
    Vec<u8> todo;  // a predecessor's end changed
    todo.assign(nb, 1);
    for (bool changed = true; changed;) {
      changed = false;
      for (u32 b : dom.rpo) {
        if (!todo[b])
          continue;
        todo[b] = 0;
        if (open[b])
          v.reset();
        else {
          enter(b, true);
          for (u32 k = evAt[b]; k < evAt[b + 1]; k++)
            v.step(events[k]);
        }
        bool eq = vis[b];
        for (u32 e = 0; e < v.n && eq; e++)
          eq = outOf(b)[e] == v.rep[e];
        if (!eq) {
          memcpy(outOf(b), v.rep.p, v.n * sizeof(u32));
          vis[b] = 1;
          changed = true;
          for (u32 t : f.blocks[b].succs)
            todo[t] = 1;
        }
      }
    }
  }

  static bool has(const u64* p, u32 e) { return p[e / 64] >> (e % 64) & 1; }
  static void set(u64* p, u32 e) { p[e / 64] |= 1ull << (e % 64); }
  static void clr(u64* p, u32 e) { p[e / 64] &= ~(1ull << (e % 64)); }
  void setReg(u64* p, u32 r) {
    set(p, ns + r);
    for (u32 a : T.ri.alias[r])
      set(p, ns + a);
  }

  // a marker is no instruction, but a safepoint reads what its table names
  static bool real(const MInst& m) { return !(m.flags & MF_DBG) || m.op == OP_SAFEPOINT; }

  // backward over m: g gets the slots and registers it reads, k (while
  // solving) what it writes, unless keep; true: m is a dead spill access
  RIVR_NOINLINE bool back(const MInst& m, u64* g, u64* k, bool keep) {
    auto write = [&](u32 e) {
      if (keep)
        return;
      clr(g, e);
      if (k)
        set(k, e);
    };
    if (m.op == OP_ASM) {
      for (u32 r = 0; r < NPHYS; r++)
        set(g, ns + r);
      return false;
    }
    if (m.op == OP_SAFEPOINT) {
      for (u32 j = 0; j < m.nu + m.aux; j++)
        if (j < m.nu)
          setReg(g, m.r[j]);
        else
          set(g, m.r[j] - first);
      return false;
    }
    i32 s = slotOf(f, m, first);
    if (s >= 0) {
      u32 x = (u32)s - first;
      i32 r = spillStoreReg(m);
      if (r >= 0) {
        if (!k && !has(g, x))
          return true;
        write(x);
        setReg(g, (u32)r);
        return false;
      }
      if (isSpillLoad(m)) {
        bool live = has(g, ns + m.r[0]);
        for (u32 a : T.ri.alias[m.r[0]])
          live |= has(g, ns + a);
        if (!k && !live)
          return true;
        write(ns + m.r[0]);
        set(g, x);
        return false;
      }
      set(g, x);
    }
    InstOpsView ov = instOperandsView(T, f, m, v.uses, v.defs);
    RegSet kept = ov.clobber ? (f.callKnown ? callPreservedOf(f, m, T.ri.directCall) : f.callPreserved) : RegSet{};
    for (u32 j = 0; j < ov.dn; j++)
      if (ov.dp[j] < NPHYS && !m.pred && !(ov.clobber && kept.has(ov.dp[j])))
        write(ns + ov.dp[j]);
    for (u32 j = 0; j < ov.un; j++)
      if (ov.up[j] < NPHYS)
        setReg(g, ov.up[j]);
    return false;
  }

  // the slots and registers live at each block's start and end
  RIVR_NOINLINE void liveness() {
    W = (ns + NPHYS + 63) / 64;
    gen.assign(nb * W, 0);
    kill.assign(nb * W, 0);
    for (u32 b = 0; b < nb; b++)
      for (u32 k = f.blocks[b].insts.n; k-- > 0;)
        if (real(f.blocks[b].insts[k]))
          back(f.blocks[b].insts[k], gen.p + b * W, kill.p + b * W, open[b]);
    solveLiveness(f, W, gen, kill, lin, &lout);
  }

  // without the moves to where the value is; loads from a register with it
  RIVR_NOINLINE void rewrite() {
    for (u32 b = 0; b < nb; b++) {
      enter(b, false);
      Vec<MInst>& is = f.blocks[b].insts;
      u32 w = 0, e = evAt[b];
      for (u32 k = 0; k < is.n; k++) {
        MInst c = is[k];
        if (e < evAt[b + 1] && events[e].at == k) {
          const Event& x = events[e];
          bool load = x.kind == EV_LOAD;
          if ((load || x.kind == EV_STORE) && v.rep[x.a] == v.rep[x.b]) {
            while (e < evAt[b + 1] && events[e].at == k)
              e++;
            continue;
          }
          for (u32 j = 0; j < v.regs.n && load; j++)
            if (v.same(v.regs[j], x.b) && T.reloadCopy(is[k].r[0], v.regs[j], c))
              break;
          for (; e < evAt[b + 1] && events[e].at == k; e++)
            v.step(events[e]);
        }
        is[w++] = c;
      }
      is.n = w;
    }
  }

  // spill stores no path reads and loads of registers none does
  RIVR_NOINLINE void dead(Vec<u8>& lost, bool dbg) {
    liveness();
    Vec<u64> cur;
    cur.resize(W);
    for (u32 b = 0; b < nb; b++) {
      Vec<MInst>& is = f.blocks[b].insts;
      for (u32 w = 0; w < W; w++)
        cur[w] = lout[b * W + w];
      u32 keep = is.n;
      for (u32 k = is.n; k-- > 0;) {
        if (real(is[k]) && back(is[k], cur.p, nullptr, open[b])) {
          if (spillStoreReg(is[k]) >= 0)
            lost[is[k].sym - first] = 1;
          else if (dbg)
            inSlot(is, keep, is[k].r[0], is[k].sym);
          continue;
        }
        is[--keep] = is[k];
      }
      u32 n = is.n - keep;
      for (u32 k = 0; k < n; k++)
        is[k] = is[keep + k];
      is.n = n;
    }
  }

  // variables said to be in register r from instruction k on are in slot s
  void inSlot(Vec<MInst>& is, u32 k, u32 r, u32 s) {
    for (; k < is.n; k++) {
      MInst& m = is[k];
      if (m.flags & MF_DBG) {
        for (u32 p = 0; p < dbgPieces(m); p++)
          if (dbgKind(m, p) == DK_REG && m.r[p] == r) {
            m.r[p] = s;
            setDbgKind(m, p, DK_SPILL);
          }
        continue;
      }
      InstOpsView ov = instOperandsView(T, f, m, v.uses, v.defs);
      if (ov.clobber || slotOf(f, m, first) == (i32)s)
        return;
      for (u32 j = 0; j < ov.dn; j++)
        if (ov.dp[j] < NPHYS && T.ri.overlaps(ov.dp[j], r))
          return;
    }
  }

  // no variable is in a slot whose store is gone, but after another one
  void unlocate(const Vec<u8>& lost) {
    Vec<u8> ok;
    for (MBlock& b : f.blocks) {
      ok.assign(ns, 0);
      for (MInst& m : b.insts) {
        if (m.flags & MF_DBG) {
          for (u32 p = 0; p < dbgPieces(m); p++)
            if (dbgKind(m, p) == DK_SPILL && m.r[p] >= first && m.r[p] < f.slots.n && lost[m.r[p] - first] && !ok[m.r[p] - first])
              setDbgKind(m, p, DK_NONE);
          continue;
        }
        i32 s = slotOf(f, m, first);
        if (s >= 0)
          ok[(u32)s - first] = 1;
      }
    }
  }

  // the candidates whose register is dead after the store
  void fuse(const Vec<Rmw>& found) {
    liveness();
    Vec<u64> cur;
    cur.resize(W);
    for (u32 q = found.n; q > 0;) {
      u32 b = found[q - 1].b;
      Vec<MInst>& is = f.blocks[b].insts;
      for (u32 w = 0; w < W; w++)
        cur[w] = lout[b * W + w];
      for (u32 k = is.n; k-- > 0 && q > 0 && found[q - 1].b == b;) {
        const Rmw c = found[q - 1];
        if (k == c.store) {
          u32 r = is[c.op].r[0], s = is[k].sym;
          bool live = has(cur.p, ns + r);
          for (u32 a : T.ri.alias[r])
            live |= has(cur.p, ns + a);
          q--;
          if (!live) {
            for (u32 j : {c.load, c.op, c.store})
              inSlot(is, j + 1, r, s);
            MInst x = is[c.op];
            T.foldSpill(f, x, 1, s);
            is[k] = x;
            is.erase(c.op);
            is.erase(c.load);
            k = c.load;
            back(x, cur.p, nullptr, open[b]);
            continue;
          }
        }
        if (real(is[k]))
          back(is[k], cur.p, nullptr, open[b]);
      }
    }
  }

  void run() {
    const u32 LIMIT = 4u << 20;  // classes of all blocks kept
    decode();
    if (nb > 1 && (size_t)nb * v.n <= LIMIT)
      solve();
    rewrite();
    if (!f.level)
      return;
    bool dbg = false;
    for (const MBlock& b : f.blocks)
      for (const MInst& m : b.insts)
        dbg |= (m.flags & MF_DBG) != 0;
    Vec<u8> lost;
    lost.assign(ns, 0);
    dead(lost, dbg);
    if (dbg)
      unlocate(lost);
  }
};
}  // namespace

// spill slot coalescing: Chaitin's coalescing (Chaitin 1982) on the spill
// slots, with their liveness from the spill code after the allocation. A
// slot interferes with those live at its stores but the one whose value the
// store copies (a register still holding it), and with those live where a
// memory operand writes it; slots copied into each other share one where
// they do not interfere, innermost copies first and along each chain of
// copies from its start (a rotation's values pair up); slots not copied stay
// apart, so a variable's debug location in one holds past its live range
void coalesceSlots(MFunc& f, Target& T, u32 first) {
  u32 ns = f.slots.n - first, W = (ns + 63) / 64, nb = f.blocks.n;
  if (ns < 2 || (size_t)ns * W > (512u << 10) || (size_t)nb * W > (2u << 20))
    return;
  Vec<u32> at;
  Vec<i32> src;
  Vec<Pair<u32, u32>> cp;
  Vec<u32> cpBlock;
  Values v(f, T, first);
  Vec<Event> ev;
  for (u32 b = 0; b < nb; b++) {
    at.push(src.n);
    v.reset();
    for (const MInst& m : f.blocks[b].insts) {
      i32 s = slotOf(f, m, first), c = -1;
      ev.clear();
      v.decode(m, 0, ev);
      if (ev.n && ev[0].kind == EV_STORE && v.rep[ev[0].b] != NONE) {
        c = (i32)(first + v.rep[ev[0].b]);
        if (c != s && f.slots[(u32)c].size == f.slots[(u32)s].size &&
            f.slots[(u32)c].align == f.slots[(u32)s].align && f.slots[(u32)c].scalable == f.slots[(u32)s].scalable) {
          cp.push(makePair((u32)s - first, (u32)c - first));
          cpBlock.push(b);
        }
      }
      for (const Event& e : ev)
        v.step(e);
      src.push(c >= 0 ? c - (i32)first : -1);
    }
  }
  if (!cp.n && ns <= 16)
    return;
  const Vec<u32>& depth = blockFreqs(f).depth;
  // the block's slots read before a store (gen) and stored (kill)
  Vec<u64> gen, kill, lin, lout;
  size_t liveWords = (size_t)nb * W;
  for (Vec<u64>* v : {&gen, &kill, &lin, &lout}) {
    v->resize((u32)liveWords);
    v->fill(0);
  }
  auto set = [](u64* s, u32 x) { s[x / 64] |= 1ull << (x % 64); };
  auto clr = [](u64* s, u32 x) { s[x / 64] &= ~(1ull << (x % 64)); };
  // slots with spill stores: the others (written otherwise) keep their own
  Vec<u8> known;
  known.assign(ns, 0);
  // left out of its middle (a side jump, a landing pad) a block's store does
  // not end what is live there
  Vec<u8> open;
  open.resize(nb);
  for (u32 b = 0; b < nb; b++) {
    const MBlock& mb = f.blocks[b];
    bool trap = false;
    for (const MInst& m : mb.insts)
      if (!(m.flags & MF_DBG) && (m.flags & MF_TRAP)) {
        trap = true;
        break;
      }
    open[b] = mb.ehPad >= 0 || sideJump(T, mb.insts) != mb.insts.n || trap;
    u64 *g = gen.p + (size_t)b * W, *k = kill.p + (size_t)b * W;
    for (u32 j = mb.insts.n; j-- > 0;) {
      const MInst& m = f.blocks[b].insts[j];
      if (m.op == OP_SAFEPOINT)
        for (u32 q = m.nu; q < m.nu + m.aux; q++)
          set(g, m.r[q] - first);
      i32 s = slotOf(f, m, first);
      if (s < 0)
        continue;
      u32 x = (u32)s - first;
      if (spillStoreReg(m) >= 0) {
        if (!open[b]) {
          clr(g, x);
          set(k, x);
        }
        known[x] = 1;
      } else
        set(g, x);
    }
  }
  solveLiveness(f, W, gen, kill, lin, &lout);
  // interference at each store; rows and members of each group's slots
  Vec<u64> row, mem, live;
  size_t matWords = (size_t)ns * W;
  row.assign((u32)matWords, 0);
  mem.assign((u32)matWords, 0);
  live.resize(W);
  for (u32 b = 0; b < nb; b++) {
    for (u32 w = 0; w < W; w++)
      live[w] = lout.p[(size_t)b * W + w];
    for (u32 j = f.blocks[b].insts.n; j-- > 0;) {
      const MInst& m = f.blocks[b].insts[j];
      if (m.op == OP_SAFEPOINT)
        for (u32 q = m.nu; q < m.nu + m.aux; q++)
          set(live.p, m.r[q] - first);
      i32 s = slotOf(f, m, first);
      if (s < 0)
        continue;
      u32 x = (u32)s - first;
      // a store; a read-modify-write (or what may write) a new value too
      bool store = spillStoreReg(m) >= 0, rmw = false;
      if (!store && !isSpillLoad(m)) {
        SchedInfo si;
        T.schedInfo(m, si);
        rmw = !si.load || si.store;
      }
      if (store || rmw) {
        u64* rx = row.p + (size_t)x * W;
        i32 skip = rmw ? -1 : src[at[b] + j];
        for (u32 w = 0; w < W; w++) {
          u64 m = live[w];
          if (w == x / 64)
            m &= ~(1ull << (x % 64));
          if (skip >= 0 && w == (u32)skip / 64)
            m &= ~(1ull << ((u32)skip % 64));
          if (!m)
            continue;
          rx[w] |= m;
          for (u64 t = m; t; t &= t - 1) {
            u32 y = w * 64 + (u32)__builtin_ctzll(t);
            set(row.p + (size_t)y * W, x);
          }
        }
      }
      if (store && !open[b])
        clr(live.p, x);
      else if (!store)
        set(live.p, x);
    }
  }
  // the copies' order: innermost first, then by the distance of their source
  // from a slot no copy stores (breadth first; cycles from any member)
  Vec<u32> first2, to, rank, queue, rep;
  first2.assign(ns + 1, 0);
  rank.assign(ns, NONE);
  for (auto& c : cp)
    first2[c.second + 1]++;
  for (u32 x = 0; x < ns; x++)
    first2[x + 1] += first2[x];
  to.resize(cp.n);
  {
    Vec<u32> fill;
    fill.resize(ns);
    for (u32 x = 0; x < ns; x++)
      fill[x] = first2[x];
    for (auto& c : cp)
      to[fill[c.second]++] = c.first;
  }
  auto walk = [&](u32 root) {
    if (rank[root] != NONE)
      return;
    rank[root] = 0;
    queue.clear();
    queue.push(root);
    for (u32 q = 0; q < queue.n; q++)
      for (u32 e = first2[queue[q]]; e < first2[queue[q] + 1]; e++)
        if (rank[to[e]] == NONE) {
          rank[to[e]] = rank[queue[q]] + 1;
          queue.push(to[e]);
        }
  };
  {
    Vec<u8> stored;
    stored.assign(ns, 0);
    for (auto& c : cp)
      stored[c.first] = 1;
    for (auto& c : cp)
      if (!stored[c.second])
        walk(c.second);
    for (auto& c : cp)
      walk(c.second);
  }
  Vec<u32> order;
  for (u32 k = 0; k < cp.n; k++)
    order.push(k);
  msort(order, [&](u32 a, u32 b) {
    u32 da = depth[cpBlock[a]], db = depth[cpBlock[b]];
    return da != db ? da > db : rank[cp[a].second] < rank[cp[b].second];
  });
  rep.resize(ns);
  for (u32 x = 0; x < ns; x++) {
    rep[x] = x;
    set(mem.p + (size_t)x * W, x);
  }
  auto find = [&](u32 x) {
    while (rep[x] != x)
      x = rep[x] = rep[rep[x]];
    return x;
  };
  auto join = [&](u32 a, u32 b) {
    const MSlot &sa = f.slots[first + a], &sb = f.slots[first + b];
    if (a == b || !known[a] || !known[b] || sa.size != sb.size || sa.align != sb.align || sa.scalable != sb.scalable)
      return false;
    u64 *ra = row.p + (size_t)a * W, *rb = row.p + (size_t)b * W;
    u64 *ma = mem.p + (size_t)a * W, *mb = mem.p + (size_t)b * W;
    for (u32 w = 0; w < W; w++)
      if (ra[w] & mb[w])
        return false;
    for (u32 w = 0; w < W; w++) {
      ra[w] |= rb[w];
      ma[w] |= mb[w];
    }
    rep[b] = a;
    return true;
  };
  for (u32 k : order) {
    u32 to = find(cp[k].first);
    join(find(cp[k].second), to);
  }
  // For functions with many spill slots, greedily color remaining
  // non-interfering spill slots of matching size/align to keep the stack frame
  // compact (disp8 encodings and lower L1i/L1d footprint).
  if (ns > 16) {
    struct BucketKey {
      u64 size;
      u32 align;
      bool scalable;
    };
    Vec<BucketKey> bkeys;
    Vec<Vec<u32>> breps;
    auto bucketOf = [&](const MSlot& s) -> Vec<u32>& {
      for (u32 i = 0; i < bkeys.n; i++)
        if (bkeys[i].size == s.size && bkeys[i].align == s.align && bkeys[i].scalable == s.scalable)
          return breps[i];
      bkeys.push(BucketKey{s.size, s.align, s.scalable});
      return breps.add();
    };
    Vec<u8> single;
    single.assign(ns, 1);
    for (u32 x = 0; x < ns; x++)
      if (find(x) != x)
        single[find(x)] = 0;
    for (u32 x = 0; x < ns; x++) {
      if (find(x) != x || !known[x])
        continue;
      Vec<u32>& reps = bucketOf(f.slots[first + x]);
      bool merged = false;
      bool sx = single[x] != 0;
      u32 xw = x >> 6;
      u64 xbit = 1ull << (x & 63);
      for (u32 r : reps) {
        if (sx && (row.p[(size_t)r * W + xw] & xbit))
          continue;
        if (join(r, x)) {
          single[r] = 0;
          merged = true;
          break;
        }
      }
      if (!merged)
        reps.push(x);
    }
  }
  // the slot whose value a shared one holds, by the block's accesses: a
  // marker of another one's has no location
  struct Holder {
    u32 slot, block;
  };
  Vec<Holder> holds;
  Vec<u8> shared;
  holds.assign(ns, Holder{0, NONE});
  shared.assign(ns, 0);
  for (u32 x = 0; x < ns; x++)
    shared[find(x)] |= find(x) != x;
  for (u32 b = 0; b < nb; b++)
    for (MInst& m : f.blocks[b].insts) {
      if (m.op == OP_SAFEPOINT) {
        for (u32 q = m.nu; q < m.nu + m.aux; q++)
          m.r[q] = first + find(m.r[q] - first);
      } else if (m.flags & MF_DBG) {
        for (u32 p = 0; p < dbgPieces(m); p++)
          if (dbgKind(m, p) == DK_SPILL && m.r[p] >= first && m.r[p] < f.slots.n) {
            u32 x = m.r[p] - first, r = find(x);
            bool in = lin.p[(size_t)b * W + x / 64] >> (x % 64) & 1;
            if (shared[r] && (holds[r].block == b ? holds[r].slot != x : !in))
              setDbgKind(m, p, DK_NONE);
            else
              m.r[p] = first + r;
          }
      } else if (slotOf(f, m, first) >= 0) {
        u32 x = m.sym - first, r = find(x);
        holds[r] = {x, b};
        m.sym = first + r;
      }
    }
  for (u32 x = 0; x < ns; x++)
    if (find(x) != x)
      f.slots[first + x] = MSlot{0, 1, 0};
}

void cleanSpills(MFunc& f, Target& T, u32 first) {
  // a second return finds the registers of the first
  if (first < f.slots.n && !f.returnsTwice)
    Spills(f, T, first).run();
}

void fuseSpills(MFunc& f, Target& T, u32 first) {
  Vec<Rmw> found;
  for (u32 b = 0; b < f.blocks.n && first < f.slots.n; b++) {
    const Vec<MInst>& is = f.blocks[b].insts;
    u32 l = NONE, o = NONE;  // the last two instructions
    for (u32 k = 0; k < is.n; k++) {
      const MInst& m = is[k];
      if (m.flags & MF_DBG)
        continue;
      i32 s = l != NONE ? slotOf(f, m, first) : -1;
      if (s >= 0 && slotOf(f, is[l], first) == s && isSpillLoad(is[l])) {
        const MInst& a = is[o];
        i32 r = spillStoreReg(m);
        bool ok = r >= 0 && is[l].r[0] == (u32)r && a.nd == 1 && a.nu && a.r[0] == (u32)r && a.r[1] == (u32)r;
        for (u32 j = 2; j <= a.nu && ok; j++)
          ok = a.r[j] < NPHYS && !T.ri.overlaps(a.r[j], (u32)r);
        MInst x = a;
        if (ok && T.foldSpill(f, x, 1, m.sym) && !x.nd)
          found.push(Rmw{b, l, o, k});
      }
      l = o;
      o = k;
    }
  }
  if (found.n && !f.returnsTwice)
    Spills(f, T, first).fuse(found);
}
