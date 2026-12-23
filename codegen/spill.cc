// rivr - spill code across blocks: values in several places, motion, liveness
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

// Which spill slots and registers hold the same value: a partition, met over
// the predecessors (Kildall, "A Unified Approach to Global Program
// Optimization", POPL 1973). A class has slots of one size and the registers
// equal to them in that size, its name is the first slot; registers without a
// slot are in none.
struct Values {
  const MFunc& f;
  Target& T;
  u32 first, ns, n;
  u32 ix[NPHYS];  // the registers spill code moves, the others: the last
  Vec<u32> rep;   // the slots' classes, then the registers'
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
      if (moved.has(r))
        ix[r] = n++;
    for (u32 r = 0; r < NPHYS; r++)
      if (!moved.has(r))
        ix[r] = n;
    rep.resize(++n);
    head.resize(ns);
    next.resize(ns);
  }
  void reset() {
    for (u32 e = 0; e < n; e++)
      rep[e] = e < ns ? e : NONE;
  }
  bool same(u32 r, u32 s) const { return rep[ix[r]] == rep[s]; }
  void forget(u32 r) {
    rep[ix[r]] = NONE;
    for (u32 a : T.ri.alias[r])
      rep[ix[a]] = NONE;
  }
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
  void load(u32 r, u32 s) {
    forget(r);
    rep[ix[r]] = rep[s];
  }
  void store(u32 s, u32 r) {
    if (same(r, s))
      return;
    leave(s);
    u32 c = rep[ix[r]];
    if (c != NONE && (f.slots[first + c].size != f.slots[first + s].size ||
                      f.slots[first + c].scalable != f.slots[first + s].scalable))
      c = NONE;
    if (c == NONE)
      rep[ix[r]] = s;
    else if (c < s)
      rep[s] = c;
    else
      for (u32 e = s; e < n; e++)
        if (rep[e] == c)
          rep[e] = s;
  }
  // over instruction m
  void step(const MInst& m) {
    if (m.flags & MF_DBG)
      return;
    if (m.op == OP_ASM) {
      reset();
      return;
    }
    i32 s = slotOf(f, m, first);
    if (s >= 0) {
      s -= (i32)first;
      if (isSpillLoad(T, m)) {
        load(m.r[0], (u32)s);
        return;
      }
      i32 r = spillStoreReg(T, m);
      if (r >= 0) {
        store((u32)s, (u32)r);
        return;
      }
      SchedInfo si;
      T.schedInfo(m, si);
      if (!si.load || si.store)
        leave((u32)s);
    }
    u32 cd, cs, to = NONE;
    bool copy = !m.pred && T.isCopy(m, cd, cs) && cd < NPHYS && cs < NPHYS && ix[cd] != n - 1 && T.ri.cls[cd] == T.ri.cls[cs] &&
                !T.ri.overlaps(cd, cs);
    if (copy && rep[ix[cs]] != NONE &&
        ((!m.aux && !m.imm && (T.ri.cls[cd] == RC_INT || (T.ri.cls[cd] == RC_FP && f.slots[first + rep[ix[cs]]].size <= 8))) ||
         (T.ri.cls[cd] != RC_INT && T.fullCopy(m))))
      to = rep[ix[cs]];
    InstOpsView ov = instOperandsView(T, f, m, uses, defs);
    if (ov.clobber)
      for (u32 r = 0; r < NPHYS; r++)
        if (rep[ix[r]] != NONE && !f.callPreserved.has(r) && (!T.ri.calleeSaved.has(r) || T.ri.vecClobbered.has(r)))
          forget(r);
    for (u32 j = 0; j < ov.dn; j++)
      if (ov.dp[j] < NPHYS && !(ov.clobber && f.callPreserved.has(ov.dp[j])))
        forget(ov.dp[j]);
    if (to != NONE)
      rep[ix[cd]] = to;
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
  const Vec<double>& freq;
  Values v;
  u32 nb, ns;
  Vec<Vec<u32>> preds;
  Vec<u32> order;  // reverse postorder
  Vec<i32> idom;
  Vec<u32> region;
  Vec<u8> inRegion;
  Vec<u8> open, vis;  // left out of its middle; out known
  Vec<u32> out;       // the classes at each block's end
  Vec<u64> gen, kill, lin, lout;
  u32 W = 0;
  Vec<u8> hoisted, above;  // slots whose stores moved, over several blocks

  Spills(MFunc& f, Target& T, u32 first, const Vec<double>& freq) : f(f), T(T), first(first), freq(freq), v(f, T, first), nb(f.blocks.n), ns(v.ns) {
    blockPreds(f, preds);
    Vec<i32> place;
    blockDominators(f, idom, &place);
    u32 reached = 0;
    for (u32 b = 0; b < nb; b++)
      reached += place[b] >= 0;
    order.resize(reached);
    for (u32 b = 0; b < nb; b++)
      if (place[b] >= 0)
        order[(u32)place[b]] = b;
    open.resize(nb);
    inRegion.resize(nb);
    for (u32 b = 0; b < nb; b++)
      open[b] = f.blocks[b].ehPad >= 0 || sideJump(T, f.blocks[b].insts) != f.blocks[b].insts.n;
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
    for (bool changed = true; changed;) {
      changed = false;
      for (u32 b : order) {
        if (open[b])
          v.reset();
        else {
          enter(b, true);
          for (const MInst& m : f.blocks[b].insts)
            v.step(m);
        }
        bool eq = vis[b];
        for (u32 e = 0; e < v.n && eq; e++)
          eq = outOf(b)[e] == v.rep[e];
        if (!eq) {
          memcpy(outOf(b), v.rep.p, v.n * sizeof(u32));
          vis[b] = 1;
          changed = true;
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
    i32 s = slotOf(f, m, first);
    if (s >= 0) {
      u32 x = (u32)s - first;
      i32 r = spillStoreReg(T, m);
      if (r >= 0) {
        if (!k && !has(g, x))
          return true;
        write(x);
        setReg(g, (u32)r);
        return false;
      }
      if (isSpillLoad(T, m)) {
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
    for (u32 j = 0; j < ov.dn; j++)
      if (ov.dp[j] < NPHYS && !m.pred && !(ov.clobber && f.callPreserved.has(ov.dp[j])))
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
        if (!(f.blocks[b].insts[k].flags & MF_DBG))
          back(f.blocks[b].insts[k], gen.p + b * W, kill.p + b * W, open[b]);
    solveLiveness(f, W, gen, kill, lin, &lout);
  }

  // m, with ld the load of what it stores, goes to the ends of b's
  // predecessors where it moves something, if that is less often than at the
  // frequency it has: partial redundancies (Morel and Renvoise, "Global
  // Optimization by Suppression of Partial Redundancies", CACM 1979)
  bool toPreds(u32 b, const MInst& m, const MInst* ld, double most) {
    bool load = isSpillLoad(T, m);
    u32 s = m.sym - first, r = load ? m.r[0] : (u32)spillStoreReg(T, m), from = ld ? ld->sym - first : NONE;
    if (above[s] || (ld && above[from]))
      return false;
    double cost = 0;
    u32 n = 0;
    Vec<Pair<u32, u32>> need;  // the block, its jump
    for (u32 p : preds[b]) {
      if (!vis[p])
        return false;
      const u32* o = outOf(p);
      if (o[s] == (ld ? o[from] : o[v.ix[r]]))
        continue;
      i32 j = lastJump(f, T, p);
      if (p == b || f.blocks[p].succs.n != 1 || open[p] || j < 0)
        return false;
      need.push(makePair(p, (u32)j));
      n += ld ? 2 : 1;
      cost += freq[p] * (ld ? 2 : 1);
    }
    if (cost >= most || n > (f.size ? 1 : preds[b].n / 2 + 1))
      return false;
    for (auto& e : need) {
      Vec<MInst>& is = f.blocks[e.first].insts;
      u32 at = e.second;
      memcpy(v.rep.p, outOf(e.first), v.n * sizeof(u32));
      auto put = [&](MInst x) {
        x.line = is[at].line;
        x.file = is[at].file;
        x.site = is[at].site;
        v.step(x);
        is.insert(at++, x);
      };
      if (ld)
        put(*ld);
      put(m);
      memcpy(outOf(e.first), v.rep.p, v.n * sizeof(u32));
    }
    return true;
  }

  // store m of register r at the start of b may go up to the start of a block
  // that dominates it: in the region between them nothing touches its slot or
  // register, and no way out of it reads the slot
  bool upDom(u32 b, const MInst& m, u32 r) {
    const u32 STEPS = 8, REGION = 64;
    u32 s = m.sym - first, h = b;
    if (hoisted[s])
      return false;
    region.clear();
    region.push(b);
    inRegion[b] = 1;
    bool moved = false, ok = true;
    for (u32 k = 0; k < STEPS && h && ok && !moved; k++) {
      // the blocks from the dominator down to h
      u32 q = region.n, up = (u32)idom[h];
      if (!inRegion[up]) {
        region.push(up);
        inRegion[up] = 1;
      }
      auto climb = [&](u32 x) {
        for (u32 p : preds[x]) {
          ok &= p != b && vis[p];
          if (!inRegion[p]) {
            region.push(p);
            inRegion[p] = 1;
          }
        }
      };
      climb(h);
      for (u32 j = q + 1; j < region.n && ok; j++) {
        climb(region[j]);
        ok &= region.n <= REGION;
      }
      for (u32 j = q; j < region.n && ok; j++)
        ok = free(region[j], m.sym, r);
      for (u32 x : region)
        for (u32 y : f.blocks[x].succs)
          ok &= x == b || inRegion[y] || !has(lin.p + y * W, s);
      h = up;
      moved = ok && h && preds[h].n > 1 && !f.blocks[h].isEhPad && toPreds(h, m, nullptr, freq[b]);
    }
    for (u32 x : region)
      inRegion[x] = 0;
    above[s] |= moved;
    return moved;
  }

  // block b leaves slot s and register r alone
  bool free(u32 b, u32 s, u32 r) {
    if (open[b] || f.blocks[b].isEhPad)
      return false;
    for (const MInst& m : f.blocks[b].insts) {
      if (m.flags & MF_DBG)
        continue;
      if (m.op == OP_ASM || slotOf(f, m, first) == (i32)s)
        return false;
      InstOpsView ov = instOperandsView(T, f, m, v.uses, v.defs);
      if (ov.clobber)
        return false;
      for (u32 j = 0; j < ov.dn; j++)
        if (ov.dp[j] < NPHYS && T.ri.overlaps(ov.dp[j], r))
          return false;
    }
    return true;
  }

  RIVR_NOINLINE bool motion() {
    liveness();
    hoisted.assign(ns, 0);
    above.assign(ns, 0);
    bool changed = false;
    Vec<i32> from;  // by register: the block's first load of it, untouched before
    Vec<u8> loaded, stored;
    for (u32 q = order.n; q-- > 0;) {
      u32 b = order[q];
      if (!b || !preds[b].n || f.blocks[b].isEhPad)
        continue;
      RegSet used, def;
      from.assign(NPHYS, -1);
      loaded.assign(ns, 0);
      stored.assign(ns, 0);
      Vec<MInst> seen;
      bool join = preds[b].n > 1;
      for (u32 k = 0; k < f.blocks[b].insts.n; k++) {
        MInst m = f.blocks[b].insts[k];
        if (m.flags & MF_DBG)
          continue;
        if (m.op == OP_ASM || m.op == OP_TABLE || blockJump(T, m))
          break;
        u32 fresh = NONE;  // the register m loads for from
        i32 s = slotOf(f, m, first);
        if (s >= 0) {
          u32 x = (u32)s - first;
          i32 r = spillStoreReg(T, m);
          bool load = r < 0 && isSpillLoad(T, m), moved = false;
          if (load && !stored[x] && !used.has(m.r[0]) && !def.has(m.r[0])) {
            moved = join && toPreds(b, m, nullptr, freq[b]);
            if (!moved) {
              fresh = m.r[0];
              from[fresh] = (i32)seen.n;
              seen.push(m);
            }
          } else if (r >= 0 && !stored[x] && !loaded[x]) {
            if (!def.has((u32)r))
              moved = (join && toPreds(b, m, nullptr, freq[b])) || upDom(b, m, (u32)r);
            else if (join && from[(u32)r] >= 0)
              moved = toPreds(b, m, &seen[(u32)from[(u32)r]], freq[b]);
          }
          if (moved) {
            if (r >= 0)
              hoisted[x] = 1;
            f.blocks[b].insts.erase(k--);
            changed = true;
            continue;
          }
          SchedInfo si;
          if (!load && r < 0)
            T.schedInfo(m, si);
          if (load || (r < 0 && si.load))
            loaded[x] = 1;
          if (!load && (r >= 0 || !si.load || si.store)) {
            stored[x] = 1;
            for (i32& e : from)
              if (e >= 0 && seen[(u32)e].sym == m.sym)
                e = -1;
          }
        }
        InstOpsView ov = instOperandsView(T, f, m, v.uses, v.defs);
        if (ov.clobber)
          break;
        auto touch = [&](RegSet& set, u32 r) {
          set.set(r);
          for (u32 a : T.ri.alias[r])
            set.set(a);
        };
        for (u32 j = 0; j < ov.un; j++)
          if (ov.up[j] < NPHYS)
            touch(used, ov.up[j]);
        for (u32 j = 0; j < ov.dn; j++) {
          u32 d = ov.dp[j];
          if (d >= NPHYS)
            continue;
          touch(def, d);
          if (d != fresh)
            from[d] = -1;
          for (u32 a : T.ri.alias[d])
            from[a] = -1;
        }
      }
    }
    return changed;
  }

  // without the moves to where the value is; loads from a register with it
  RIVR_NOINLINE void rewrite() {
    for (u32 b = 0; b < nb; b++) {
      enter(b, false);
      Vec<MInst>& is = f.blocks[b].insts;
      u32 w = 0;
      for (u32 k = 0; k < is.n; k++) {
        MInst m = is[k];
        i32 s = slotOf(f, m, first);
        bool load = s >= 0 && isSpillLoad(T, m);
        i32 r = load ? (i32)m.r[0] : s >= 0 ? spillStoreReg(T, m)
                                            : -1;
        if (r >= 0 && v.same((u32)r, (u32)s - first))
          continue;
        MInst c = m;
        for (u32 x = 0; x < NPHYS && load; x++)
          if (v.same(x, (u32)s - first) && T.reloadCopy(m.r[0], x, c))
            break;
        v.step(m);
        is[w++] = c;
      }
      is.n = w;
    }
  }

  // spill stores no path reads and loads of registers none does
  RIVR_NOINLINE bool dead(Vec<u8>& lost, bool dbg) {
    liveness();
    Vec<u64> cur;
    cur.resize(W);
    bool changed = false;
    for (u32 b = 0; b < nb; b++) {
      Vec<MInst>& is = f.blocks[b].insts;
      for (u32 w = 0; w < W; w++)
        cur[w] = lout[b * W + w];
      u32 keep = is.n;
      for (u32 k = is.n; k-- > 0;) {
        if (!(is[k].flags & MF_DBG) && back(is[k], cur.p, nullptr, open[b])) {
          changed = true;
          if (spillStoreReg(T, is[k]) >= 0)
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
    return changed;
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
        if (!(is[k].flags & MF_DBG))
          back(is[k], cur.p, nullptr, open[b]);
      }
    }
  }

  void run() {
    const u32 LIMIT = 4u << 20;  // classes of all blocks kept
    if (nb > 1 && (size_t)nb * v.n <= LIMIT) {
      solve();
      if (f.level && freq.n == nb && motion())
        solve();
    }
    rewrite();
    if (!f.level)
      return;
    bool dbg = false;
    for (const MBlock& b : f.blocks)
      for (const MInst& m : b.insts)
        dbg |= (m.flags & MF_DBG) != 0;
    Vec<u8> lost;
    lost.assign(ns, 0);
    while (dead(lost, dbg)) {
    }
    if (dbg)
      unlocate(lost);
  }
};
}  // namespace

void moveSpills(MFunc& f, Target& T, u32 first, const Vec<double>& freq) {
  // a second return finds the registers of the first
  if (first < f.slots.n && !f.returnsTwice)
    Spills(f, T, first, freq).run();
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
      if (s >= 0 && slotOf(f, is[l], first) == s && isSpillLoad(T, is[l])) {
        const MInst& a = is[o];
        i32 r = spillStoreReg(T, m);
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
    Spills(f, T, first, Vec<double>()).fuse(found);
}
