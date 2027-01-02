// rivr - clears registers and spill slots whose value is dead, for a collector that searches the stack
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/cfg.h"
#include "codegen/spill.h"
#include "codegen/target.h"

namespace {
// The places are the integer registers, then the spill slots from first on. A set has W words.
struct Stale {
  MFunc& f;
  Target& T;
  u32 first, nb, n, W;
  RegSet ints, inUse;  // the registers of order[RC_INT]; those the function writes anyway
  Vec<u8> slotInt;     // slots that hold integers
  Vec<u64> track;      // the places to clear: registers that calls keep, slots of integers
  Vec<u64> liveIn, liveOut, callIn, callOut, loopIn, loopOut;
  Vec<u8> open, every;  // left out of its middle; 2: in each round of its loop, which has no loops in it, 1: in some
  Vec<u32> loopOf;      // by block: that loop, from 1 on
  Vec<u8> rare;         // entered from blocks that run far more often: clears at its start what its calls and later ones need
  struct Clear {
    u32 at, place;
  };
  Vec<Clear> clears;
  Vec<u32> uses, defs;

  Stale(MFunc& f, Target& T, u32 first) : f(f), T(T), first(first), nb(f.blocks.n), n(NPHYS + f.slots.n - first), W((n + 63) / 64) {
    for (u32 r : T.ri.order[RC_INT])
      ints.set(r);
  }
  static bool has(const u64* s, u32 x) { return s[x / 64] >> (x % 64) & 1; }
  static void set(u64* s, u32 x) { s[x / 64] |= 1ull << (x % 64); }
  static void clr(u64* s, u32 x) { s[x / 64] &= ~(1ull << (x % 64)); }

  // use(place) for what m reads, def(place) for what it writes alone; whether it is a call
  template <class U, class D>
  bool visit(const MInst& m, U use, D def) {
    if (m.op == OP_SAFEPOINT) {
      for (u32 k = 0; k < m.nu; k++)
        if (ints.has(m.r[k]))
          use(m.r[k]);
      for (u32 k = m.nu; k < m.nu + m.aux; k++)
        if (m.r[k] >= first)
          use(NPHYS + m.r[k] - first);
      return false;
    }
    if (m.flags & MF_DBG || m.op == OP_TABLE)
      return false;
    InstOpsView o = instOperandsView(T, f, m, uses, defs);
    for (u32 k = 0; k < o.dn; k++)
      if (ints.has(o.dp[k]))
        def(o.dp[k]);
    i32 s = slotOf(f, m, first);
    if (s >= 0 && spillStoreReg(m) >= 0)
      def(NPHYS + (u32)s - first);
    for (u32 k = 0; k < o.un; k++)
      if (ints.has(o.up[k]))
        use(o.up[k]);
    if (s >= 0 && spillStoreReg(m) < 0)
      use(NPHYS + (u32)s - first);
    return o.clobber;
  }

  void places() {
    slotInt.assign(f.slots.n - first, 1);
    track.assign(W, 0);
    for (u32 s = first; s < f.slots.n; s++)
      if (f.slots[s].taken || f.slots[s].scalable || f.slots[s].size != (u32)T.wordBits() / 8)
        slotInt[s - first] = 0;
    for (const MBlock& b : f.blocks)
      for (const MInst& m : b.insts) {
        visit(m, [](u32) {}, [&](u32 x) {
          if (x < NPHYS)
            inUse.set(x); });
        i32 s = m.flags & MF_DBG || m.op == OP_TABLE ? -1 : slotOf(f, m, first);
        if (s >= 0 && (m.flags & MF_SPILL) && !ints.has(m.nd ? m.r[0] : m.r[m.nu - 1]))
          slotInt[(u32)s - first] = 0;
      }
    for (u32 r = 0; r < NPHYS; r++)
      if (inUse.has(r) && !T.ri.callerSaved.has(r))
        set(track.p, r);
    for (u32 s = 0; s < slotInt.n; s++)
      if (slotInt[s])
        set(track.p, NPHYS + s);
  }

  void loops() {
    every.assign(nb, 0);
    const Vec<Vec<u32>>& all = naturalLoops(f);
    const DomTree& dom = blockDominators(f);
    const Preds& preds = blockPreds(f);
    Vec<u32> heads;  // by block: it is the head of a loop
    heads.assign(nb, 0);
    loopOf.assign(nb, 0);
    for (const Vec<u32>& l : all)
      heads[l[0]] = 1;
    for (u32 k = 0; k < all.n; k++) {
      const Vec<u32>& l = all[k];
      u32 h = 0;
      for (u32 b : l)
        h += heads[b];
      if (h > 1)
        continue;
      for (u32 b : l)
        loopOf[b] = k + 1;
      for (u32 b : l) {
        bool e = true;
        for (u32 p : preds[l[0]])
          e &= loopOf[p] != k + 1 || dom.dominates(b, p);
        every[b] = e ? 2 : 1;
      }
    }
  }

  bool canStart(u32 b) const {
    const Vec<MInst>& is = f.blocks[b].insts;
    return !f.blocks[b].isEhPad && is.n && is[0].op != OP_TABLE;
  }
  void rareBlocks() {
    const double FAR = 16;
    const Vec<double>& freq = blockFreqs(f).freq;
    const Preds& preds = blockPreds(f);
    rare.assign(nb, 0);
    for (u32 b = 1; b < nb; b++) {
      bool far = false;
      for (u32 p : preds[b])
        far |= freq[p] > freq[b] * FAR;
      rare[b] = far && every[b] != 2 && canStart(b);
    }
  }

  void solve() {
    Vec<u64> gen, kill, cgen, lgen, ckill, lkill;
    for (Vec<u64>* v : {&gen, &kill, &cgen, &lgen, &ckill, &lkill})
      v->assign((size_t)nb * W, 0);
    open.assign(nb, 0);
    for (u32 b = 0; b < nb; b++) {
      const Vec<MInst>& is = f.blocks[b].insts;
      bool out = f.blocks[b].ehPad >= 0 || sideJump(T, is) != is.n;
      for (const MInst& m : is)
        out |= !(m.flags & MF_DBG) && (m.flags & MF_TRAP);
      open[b] = out;
      u64 *g = gen.p + (size_t)b * W, *k = kill.p + (size_t)b * W, *cg = cgen.p + (size_t)b * W;
      u64 *ck = ckill.p + (size_t)b * W, *lg = lgen.p + (size_t)b * W, *lk = lkill.p + (size_t)b * W;
      for (u32 j = is.n; j-- > 0;) {
        bool call = visit(is[j], [](u32) {}, [&](u32 x) {
          if (!out) {
            clr(g, x);
            set(k, x);
          }
          clr(cg, x);
          set(ck, x); });
        visit(is[j], [&](u32 x) { set(g, x); }, [](u32) {});
        if (call)
          for (u32 w = 0; w < W; w++)
            cg[w] |= track[w];
      }
      for (u32 w = 0; w < W; w++) {
        lg[w] = every[b] == 2 ? cg[w] : 0;
        lk[w] = every[b] ? ck[w] : ~0ull;
      }
    }
    solveLiveness(f, W, gen, kill, liveIn, &liveOut);
    // The blocks before a rare one do not see what it asks for
    Vec<u64> seenGen, seenKill;
    seenGen.resize((size_t)nb * W);
    seenKill.resize((size_t)nb * W);
    for (u32 b = 0; b < nb; b++)
      for (size_t k = (size_t)b * W; k < (size_t)(b + 1) * W; k++) {
        seenGen[k] = rare[b] ? 0 : cgen[k];
        seenKill[k] = rare[b] ? ~0ull : ckill[k];
      }
    solveLiveness(f, W, seenGen, seenKill, callIn, &callOut);
    for (u32 b = 0; b < nb; b++)
      if (rare[b])
        for (size_t k = (size_t)b * W; k < (size_t)(b + 1) * W; k++)
          callIn[k] = cgen[k] | (callOut[k] & ~ckill[k]);
    solveLiveness(f, W, lgen, lkill, loopIn, &loopOut);
  }

  // What is cleared within block b. xg: places that may hold a value at its end, xk: cleared and not written again
  void within(u32 b, u64* xg, u64* xk) {
    const Vec<MInst>& is = f.blocks[b].insts;
    const bool hot = every[b] == 2;
    Vec<u64> live, call, known;
    live.assign(W, 0);
    call.assign(W, 0);
    known.assign(W, 0);
    for (u32 w = 0; w < W; w++) {
      live[w] = liveOut[(size_t)b * W + w];
      call[w] = (hot ? loopOut : callOut)[(size_t)b * W + w];
    }
    bool tail = true;  // no instruction goes behind a jump: what ends there is cleared in the next block
    for (u32 j = is.n; j-- > 0;) {
      const MInst& m = is[j];
      tail &= (m.flags & MF_DBG) || m.op == OP_TABLE || blockJump(T, m);
      u32 from = clears.n;
      auto ends = [&](u32 x) {
        if (tail || open[b] || !has(track.p, x) || has(live.p, x) || !has(call.p, x))
          return;
        for (u32 k = from; k < clears.n; k++)
          if (clears[k].place == x)
            return;
        clears.push(Clear{j + 1, x});
        if (!has(known.p, x))
          set(xk, x);
        set(known.p, x);
      };
      visit(m, ends, ends);
      bool isCall = visit(m, [](u32) {}, [&](u32 x) {
        if (!has(known.p, x))
          set(xg, x);
        set(known.p, x);
        clr(live.p, x);
        clr(call.p, x); });
      visit(m, [&](u32 x) { set(live.p, x); }, [](u32) {});
      if (isCall)
        for (u32 w = 0; w < W; w++)
          call[w] |= track[w];
    }
  }

  // A register for the zero of a store: dead behind instruction at of block b, and no more to save
  u32 freeReg(u32 b, u32 at) {
    Vec<u64> live;
    live.assign(W, 0);
    for (u32 w = 0; w < W; w++)
      live[w] = liveOut[(size_t)b * W + w];
    const Vec<MInst>& is = f.blocks[b].insts;
    for (u32 j = is.n; j-- > at;) {
      visit(is[j], [](u32) {}, [&](u32 x) {
        if (!open[b])
          clr(live.p, x); });
      visit(is[j], [&](u32 x) { set(live.p, x); }, [](u32) {});
    }
    for (u32 r : T.ri.scratch[RC_INT])
      if (r && ints.has(r) && !has(live.p, r))
        return r;
    for (u32 r : T.ri.order[RC_INT])
      if (!has(live.p, r) && (T.ri.callerSaved.has(r) || inUse.has(r)))
        return r;
    return 0;
  }

  void insert(u32 b) {
    Vec<MInst>& is = f.blocks[b].insts;
    Vec<MInst> to;
    to.reserve(is.n + clears.n * 2);
    msort(clears, [](const Clear& x, const Clear& y) { return x.at != y.at ? x.at < y.at : x.place < y.place; });
    u32 c = 0;
    for (u32 j = 0; j <= is.n; j++) {
      u32 zero = 0;
      for (; c < clears.n && clears[c].at == j; c++) {
        const MInst& by = is[j < is.n ? j : j - 1];
        auto put = [&](MInst m) {
          m.line = by.line, m.file = by.file, m.site = by.site;
          to.push(m);
        };
        auto clear = [&](u32 r) {
          MInst m = f.zero;
          m.r[0] = zero = r;
          put(m);
        };
        if (clears[c].place < NPHYS) {
          clear(clears[c].place);
          continue;
        }
        if (!zero) {
          u32 r = freeReg(b, j);
          if (!r)
            continue;
          clear(r);
        }
        put(T.spillStore(zero, first + clears[c].place - NPHYS, RC_INT));
      }
      if (j < is.n)
        to.push(is[j]);
    }
    is = std::move(to);
  }

  void run() {
    places();
    loops();
    rareBlocks();
    solve();
    const DomTree& dom = blockDominators(f);
    const Preds& preds = blockPreds(f);
    Vec<u64> xg, xk, xin, mask;
    Vec<Clear> all;
    Vec<u32> off;
    xg.assign((size_t)nb * W, 0);
    xk.assign((size_t)nb * W, 0);
    xin.assign((size_t)nb * W, 0);
    mask.assign((size_t)nb * W, 0);
    for (u32 b = 0; b < nb; b++) {
      off.push(all.n);
      clears.clear();
      within(b, xg.p + (size_t)b * W, xk.p + (size_t)b * W);
      for (const Clear& c : clears)
        all.push(c);
      if (canStart(b))
        for (u32 w = 0; w < W; w++) {
          size_t k = (size_t)b * W + w;
          mask[k] = track[w] & ~liveIn[k] & (every[b] == 2 ? loopIn : callIn)[k];
        }
    }
    off.push(all.n);
    // The rounds of such a loop do not clear what is old when it starts: that is done before, or else in each
    Vec<u32> enters;  // by block: the loop's head that it jumps to, from 1 on
    enters.assign(nb, 0);
    Vec<u64> entry;
    entry.assign((size_t)nb * W, 0);
    for (u32 b = 0; b < nb; b++) {
      if (every[b] != 2)
        continue;
      bool each = false;
      for (u32 p : preds[b]) {
        if (loopOf[p] == loopOf[b])
          continue;
        if (f.blocks[p].succs.n != 1 || open[p] || f.blocks[p].insts.n == 0)
          each = true;
        else
          enters[p] = b + 1;
      }
      for (u32 w = 0; w < W; w++) {
        size_t k = (size_t)b * W + w;
        entry[k] = track[w] & ~liveIn[k] & callIn[k];
        if (each && !f.blocks[b].isEhPad)
          mask[k] |= entry[k];
      }
    }
    auto before = [&](u32 b, u32 w) { return enters[b] ? entry[(size_t)(enters[b] - 1) * W + w] : 0; };
    // forward: what a place may still hold where a block starts
    for (bool any = true; any;) {
      any = false;
      for (u32 b : dom.rpo)
        for (u32 p : preds[b])
          for (u32 w = 0; w < W; w++) {
            size_t i = (size_t)p * W + w, o = (size_t)b * W + w;
            u64 x = xin[o] | ((xg[i] | (xin[i] & ~mask[i] & ~xk[i])) & ~before(p, w));
            any |= x != xin[o];
            xin[o] = x;
          }
    }
    for (u32 b : dom.rpo) {
      clears.clear();
      for (u32 w = 0; w < W; w++)
        for (u64 x = xin[(size_t)b * W + w] & mask[(size_t)b * W + w]; x; x &= x - 1)
          clears.push(Clear{0, w * 64 + (u32)__builtin_ctzll(x)});
      for (u32 k = off[b]; k < off[b + 1]; k++)
        clears.push(all[k]);
      if (enters[b]) {
        const Vec<MInst>& is = f.blocks[b].insts;
        u32 end = is.n;
        while (end && ((is[end - 1].flags & MF_DBG) || blockJump(T, is[end - 1])))
          end--;
        for (u32 w = 0; w < W; w++) {
          size_t i = (size_t)b * W + w;
          for (u64 x = (xg[i] | (xin[i] & ~mask[i] & ~xk[i])) & before(b, w); x; x &= x - 1)
            clears.push(Clear{end, w * 64 + (u32)__builtin_ctzll(x)});
        }
      }
      if (clears.n)
        insert(b);
    }
    f.codeChanged();
  }
};
}  // namespace

// A function that saves its state for a jump back from an error reads values there that no edge shows
void clearStale(MFunc& f, Target& T, u32 first) {
  if (f.zero.nd == 1 && !f.returnsTwice)
    Stale(f, T, first).run();
}
