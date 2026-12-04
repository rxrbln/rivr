// rivr - machine loop-invariant code motion
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// The constants and addresses instruction selection materializes at each
// use move out of loops (LLVM's MachineLICM; Click, "Global Code Motion /
// Global Value Numbering", PLDI 1995): per natural loop, innermost first,
// the instructions Target::invariant accepts whose operands are invariant go
// from the blocks each iteration runs to the end of the loop's preheader,
// in dominance order, and with the outer loops further out. A vreg moves
// with all its definitions (a chain like lui, addiw, slli, addi) when they
// lie in one block that dominates its reads, while the loop's register
// pressure leaves it a register. Equal definitions in a preheader merge
// (value numbering). Single-instruction constants stay rematerializable
// (codegen/regalloc.cc).
#include "codegen/frame.h"

namespace {

const u32 MULTI = UINT32_MAX;

struct Licm {
  MFunc& f;
  Target& T;
  u32 nb, nv;
  Vec<i32> idom;
  Vec<u32> rpoPos;
  Vec<Vec<u32>> preds;
  Vec<u32> us, ds;
  bool clob = false;
  // by vreg: definitions in the function, in the loop, their block and
  // first and last place there, moved and merged ones
  Vec<u32> ndef, nuse, defIn, defBlk, first, last, canon;
  Vec<u8> ok, acc, hoisted;
  Vec<u8> in, into;  // by block: in the loop, received hoisted code
  Vec<u32> touched;
  Vec<u32> cfrom;  // by loop block: its first candidate
  // a read of vreg x by a candidate defining vreg by (MULTI: other instructions)
  struct Read {
    u32 x, by;
    bool gain;  // in the loop and not a copy
  };
  Vec<Read> reads;
  // by block: vregs live at its end (bit sets), for the pressure estimate
  Vec<Vec<u64>> liveOut;
  u32 words = 0;

  Licm(MFunc& fn, Target& t) : f(fn), T(t), nb(fn.blocks.n), nv(fn.nvregs - VREG0) {}

  void ops(const MInst& m) {
    us.clear();
    ds.clear();
    T.operands(m, us, ds, clob);
  }
  static bool real(const MInst& m) { return !(m.flags & MF_DBG); }

  void prepare() {
    blockDominators(f, idom);
    preds.resize(nb);
    for (u32 b = 0; b < nb; b++)
      for (u32 s : f.blocks[b].succs) {
        bool dup = false;
        for (u32 p : preds[s])
          dup |= p == b;
        if (!dup)
          preds[s].push(b);
      }
    // reverse postorder positions of a depth-first search (dominators first)
    rpoPos.resize(nb);
    rpoPos.fill(MULTI);
    Vec<u32> order, stack, next;
    next.resize(nb);
    next.fill(0);
    stack.push(0);
    rpoPos[0] = 0;
    while (stack.n) {
      u32 b = stack.back();
      if (next[b] < f.blocks[b].succs.n) {
        u32 s = f.blocks[b].succs[next[b]++];
        if (rpoPos[s] == MULTI) {
          rpoPos[s] = 0;
          stack.push(s);
        }
        continue;
      }
      order.push(b);
      stack.pop();
    }
    for (u32 k = 0; k < order.n; k++)
      rpoPos[order[k]] = order.n - 1 - k;
    ndef.resize(nv);
    ndef.fill(0);
    nuse.resize(nv);
    nuse.fill(0);
    for (MBlock& mb : f.blocks)
      for (MInst& m : mb.insts)
        if (real(m)) {
          ops(m);
          for (u32 d : ds)
            if (isVreg(d))
              ndef[d - VREG0]++;
          for (u32 u : us)
            if (isVreg(u))
              nuse[u - VREG0]++;
        }
    for (Vec<u32>* v : {&defIn, &defBlk, &first, &last})
      v->resize(nv);
    defIn.fill(0);
    canon.resize(nv);
    for (u32 x = 0; x < nv; x++)
      canon[x] = x;
    ok.resize(nv);
    ok.fill(0);
    acc.resize(nv);
    acc.fill(0);
    cfrom.resize(nb);
    cfrom.fill(MULTI);
    hoisted.resize(nv);
    hoisted.fill(0);
    in.resize(nb);
    in.fill(0);
    into.resize(nb);
    into.fill(0);
  }

  // vreg liveness at block ends (backward dataflow to its fixpoint)
  void liveness() {
    words = (nv + 63) / 64;
    liveOut.resize(nb);
    Vec<Vec<u64>> gen, kill;
    gen.resize(nb);
    kill.resize(nb);
    for (u32 b = 0; b < nb; b++) {
      for (Vec<u64>* v : {&liveOut[b], &gen[b], &kill[b]}) {
        v->resize(words);
        v->fill(0);
      }
      Vec<MInst>& is = f.blocks[b].insts;
      for (u32 k = is.n; k-- > 0;) {
        if (!real(is[k]))
          continue;
        ops(is[k]);
        for (u32 d : ds)
          if (isVreg(d)) {
            u32 x = d - VREG0;
            kill[b][x >> 6] |= 1ull << (x & 63);
            gen[b][x >> 6] &= ~(1ull << (x & 63));
          }
        for (u32 u : us)
          if (isVreg(u)) {
            u32 x = u - VREG0;
            gen[b][x >> 6] |= 1ull << (x & 63);
          }
      }
    }
    for (bool again = true; again;) {
      again = false;
      for (u32 b = nb; b-- > 0;)
        for (u32 s : f.blocks[b].succs)
          for (u32 w = 0; w < words; w++) {
            u64 li = gen[s][w] | (liveOut[s][w] & ~kill[s][w]), o = liveOut[b][w] | li;
            if (o != liveOut[b][w]) {
              liveOut[b][w] = o;
              again = true;
            }
          }
    }
  }

  // the most vregs of each class live at once in the blocks of body
  void pressure(const Vec<u32>& body, u32* most) {
    Vec<u64> live;
    live.resize(words);
    for (u32 b : body) {
      u32 cnt[RC_COUNT] = {};
      for (u32 w = 0; w < words; w++) {
        live[w] = liveOut[b][w];
        for (u64 x = live[w]; x; x &= x - 1)
          cnt[f.vclass[w * 64 + __builtin_ctzll(x)]]++;
      }
      Vec<MInst>& is = f.blocks[b].insts;
      for (u32 k = is.n; k-- > 0;) {
        if (!real(is[k]))
          continue;
        ops(is[k]);
        for (u32 d : ds)
          if (isVreg(d)) {
            u32 x = d - VREG0;
            if (live[x >> 6] >> (x & 63) & 1) {
              live[x >> 6] &= ~(1ull << (x & 63));
              cnt[f.vclass[x]]--;
            }
          }
        for (u32 u : us)
          if (isVreg(u)) {
            u32 x = u - VREG0;
            if (!(live[x >> 6] >> (x & 63) & 1)) {
              live[x >> 6] |= 1ull << (x & 63);
              cnt[f.vclass[x]]++;
            }
          }
        for (u32 c = 0; c < RC_COUNT; c++)
          if (cnt[c] > most[c])
            most[c] = cnt[c];
      }
    }
  }

  bool dominates(u32 a, u32 b) { return blockDominates(idom, a, b); }

  // the instructions of loop body (header h) that compute the same value in
  // each iteration move to the preheader
  bool hoist(u32 h, Vec<u32>& body) {
    i32 pre = -1;
    for (u32 b : body)
      in[b] = 1;
    for (u32 p : preds[h])
      if (!in[p]) {
        if (pre >= 0) {
          pre = -2;
          break;
        }
        pre = (i32)p;
      }
    bool done = false;
    if (pre >= 0 && f.blocks[pre].succs.n == 1)
      done = move(h, (u32)pre, body);
    for (u32 b : body)
      in[b] = 0;
    return done;
  }

  bool invPhys(u32 r, const RegSet& defd, bool calls) {
    return !T.ri.allocatable.has(r) && !defd.has(r) && !(calls && T.ri.callerSaved.has(r));
  }

  bool move(u32 h, u32 P, Vec<u32>& body) {
    Vec<MInst>& pi = f.blocks[P].insts;
    i32 jt = (i32)pi.n - 1;
    while (jt >= 0 && !real(pi[jt]))
      jt--;
    if (jt < 0 || pi[jt].op == OP_TABLE || T.symKind(pi[jt].op) != SYM_BLOCK || pi[jt].sym != h)
      return false;
    msort(body, [&](u32 a, u32 b) { return rpoPos[a] < rpoPos[b]; });
    // the loop's definitions
    RegSet defd;
    bool calls = false;
    touched.clear();
    for (u32 b : body) {
      Vec<MInst>& is = f.blocks[b].insts;
      for (u32 k = 0; k < is.n; k++) {
        if (!real(is[k]))
          continue;
        ops(is[k]);
        calls |= clob;
        for (u32 d : ds) {
          if (!isVreg(d)) {
            defd.set(d);
            continue;
          }
          u32 x = d - VREG0;
          if (!defIn[x]++) {
            touched.push(x);
            defBlk[x] = b;
            first[x] = k;
          } else if (defBlk[x] != b)
            defBlk[x] = MULTI;
          last[x] = k;
        }
      }
    }
    for (u32 x : touched)
      ok[x] = defIn[x] == ndef[x] && defBlk[x] != MULTI;
    // candidates: instructions the target accepts, defining vregs only, in
    // blocks each iteration runs (dominating the latches): moving those
    // always saves more than the register their value holds
    Vec<std::pair<u32, u32>> cand;
    for (u32 b : body) {
      cfrom[b] = cand.n;
      bool every = true;
      for (u32 p : preds[h])
        every &= !in[p] || dominates(b, p);
      Vec<MInst>& is = f.blocks[b].insts;
      for (u32 k = 0; k < is.n; k++) {
        MInst& m = is[k];
        if (!real(m))
          continue;
        ops(m);
        bool c = every && !(m.flags & MF_VOL) && !m.pred && !clob && ds.n && T.invariant(m);
        for (u32 d : ds)
          c &= isVreg(d);
        if (c)
          cand.push(std::make_pair(b, k));
        else
          for (u32 d : ds)
            if (isVreg(d))
              ok[d - VREG0] = 0;
      }
    }
    // a vreg's reads: by its own chain after its first definition, else
    // after its last one in its block or in blocks it dominates; the others
    // by their reader's (first) vreg if that is a candidate
    reads.clear();
    for (u32 b = 0; b < nb; b++) {
      Vec<MInst>& is = f.blocks[b].insts;
      for (u32 k = 0, j = cfrom[b]; k < is.n; k++) {
        if (!real(is[k]))
          continue;
        while (j < cand.n && cand[j].first == b && cand[j].second < k)
          j++;
        bool isc = j < cand.n && cand[j].first == b && cand[j].second == k;
        u32 cd, cs;
        bool gain = in[b] && !T.isCopy(is[k], cd, cs);
        ops(is[k]);
        for (u32 u : us) {
          if (!isVreg(u) || !ok[u - VREG0])
            continue;
          u32 x = u - VREG0;
          bool self = false;
          for (u32 d : ds)
            self |= d == u;
          if (b == defBlk[x] ? (self ? k <= first[x] : k <= last[x]) : !dominates(defBlk[x], b))
            ok[x] = 0;
          if (!self)
            reads.push(Read{x, isc ? is[k].r[0] - VREG0 : MULTI, gain});
        }
      }
    }
    // to the fixpoint: operands defined outside, by moving vregs or
    // invariant physical registers
    Vec<u8> live;
    live.resize(cand.n);
    live.fill(1);
    for (bool again = true; again;) {
      again = false;
      for (u32 c = 0; c < cand.n; c++) {
        if (!live[c])
          continue;
        auto [b, k] = cand[c];
        ops(f.blocks[b].insts[k]);
        bool good = true;
        for (u32 d : ds)
          good &= ok[d - VREG0] != 0;
        for (u32 u : us)
          if (!isVreg(u))
            good &= invPhys(u, defd, calls);
          else if (defIn[u - VREG0])
            good &= ok[u - VREG0] != 0;
        if (good)
          continue;
        live[c] = 0;
        for (u32 d : ds)
          if (ok[d - VREG0]) {
            ok[d - VREG0] = 0;
            again = true;
          }
      }
    }
    // the register pressure: a moved vreg read in the loop holds a register
    // over all of it; the moves stay within the registers the loop leaves
    // free (in a loop with calls the callee-saved ones), so nothing spills
    // in it. Readers first, so an operand only they read takes none
    u32 most[RC_COUNT] = {}, room[RC_COUNT] = {};
    pressure(body, most);
    for (u32 c = 0; c < RC_COUNT; c++)
      for (u32 r : f.order[c].n ? f.order[c] : T.ri.order[c])
        room[c] += !calls || !T.ri.callerSaved.has(r);
    msort(reads, [](const Read& a, const Read& b) { return a.x < b.x; });
    for (u32 c = cand.n; c-- > 0;) {
      if (!live[c])
        continue;
      auto [b, k] = cand[c];
      ops(f.blocks[b].insts[k]);
      for (u32 d : ds) {
        u32 x = d - VREG0;
        if (!ok[x] || last[x] != k)
          continue;
        u32 lo = 0, hi = reads.n;
        while (lo < hi) {
          u32 mid = (lo + hi) / 2;
          if (reads[mid].x < x)
            lo = mid + 1;
          else
            hi = mid;
        }
        // one rematerializable instruction read only by copies saves nothing
        // (LLVM's MachineLICM keeps such cheap ones in the loop too); beside
        // calls one definition (no chain) saves less than the callee-saved
        // register it would take
        bool cheap = ndef[x] == 1 && T.remat(f.blocks[b].insts[k]), held = false, gain = !cheap;
        for (; lo < reads.n && reads[lo].x == x; lo++) {
          bool moved = reads[lo].by != MULTI && acc[reads[lo].by];
          held |= !moved;
          gain |= moved || reads[lo].gain;
        }
        gain &= !(ndef[x] == 1 && calls && held);
        u8 cl = f.vclass[x];
        acc[x] = gain && (!held || most[cl] < room[cl]);
        most[cl] += held && acc[x];
        ok[x] = acc[x];
      }
    }
    // the vregs left out take their chains and readers with them
    for (bool again = true; again;) {
      again = false;
      for (u32 c = 0; c < cand.n; c++) {
        if (!live[c])
          continue;
        ops(f.blocks[cand[c].first].insts[cand[c].second]);
        bool good = true;
        for (u32 d : ds)
          good &= ok[d - VREG0] != 0;
        for (u32 u : us)
          if (isVreg(u) && defIn[u - VREG0])
            good &= ok[u - VREG0] != 0;
        if (good)
          continue;
        live[c] = 0;
        for (u32 d : ds)
          if (ok[d - VREG0]) {
            ok[d - VREG0] = 0;
            again = true;
          }
      }
    }
    // out of the blocks in dominance order, before the preheader's jump
    Vec<MInst> moved;
    Vec<u8> go;
    for (u32 c = 0, j = 0; j < body.n; j++) {
      u32 b = body[j];
      Vec<MInst>& is = f.blocks[b].insts;
      go.resize(is.n);
      go.fill(0);
      for (; c < cand.n && cand[c].first == b; c++)
        go[cand[c].second] = live[c];
      u32 w = 0;
      for (u32 k = 0; k < is.n; k++) {
        if (go[k]) {
          moved.push(is[k]);
          for (u32 d = 0; d < is[k].nd; d++)
            hoisted[is[k].r[d] - VREG0] = 1;
        } else
          is[w++] = is[k];
      }
      is.resize(w);
    }
    for (u32 x : touched)
      defIn[x] = ok[x] = acc[x] = 0;
    for (u32 b : body)
      cfrom[b] = MULTI;
    if (!moved.n)
      return false;
    // at the source position of the preheader's jump (the line table)
    for (u32 k = 0; k < moved.n; k++) {
      MInst m = moved[k];
      m.line = pi[jt + k].line;
      m.file = pi[jt + k].file;
      m.site = pi[jt + k].site;
      pi.insert((u32)jt + k, m);
    }
    into[P] = 1;
    return true;
  }

  // --- value numbering of the hoisted definitions of a preheader: a vreg
  // whose definitions equal an earlier one's, reading the same values,
  // takes its place ---
  u32 rep(u32 x) {
    while (canon[x] != x)
      x = canon[x];
    return x;
  }
  bool same(const MInst& a, u32 ta, const MInst& b, u32 tb) {
    if (a.op != b.op || a.nd != b.nd || a.nu != b.nu || a.flags != b.flags || a.base != b.base || a.index != b.index ||
        a.shift != b.shift || a.imm != b.imm || a.sym != b.sym || a.aux != b.aux || a.msize != b.msize)
      return false;
    for (u32 j = a.nd; j < (u32)a.nd + a.nu; j++) {
      u32 x = a.r[j], y = b.r[j];
      if (x == ta || y == tb) {
        if (x != ta || y != tb)
          return false;
      } else if (isVreg(x) && isVreg(y) ? rep(x - VREG0) != rep(y - VREG0) : x != y)
        return false;
    }
    return true;
  }
  u8 sub(u32 x) { return x < f.vsub.n ? f.vsub[x] : 0; }
  void number(u32 P) {
    Vec<MInst>& is = f.blocks[P].insts;
    // the definitions of hoisted vregs (by instructions defining nothing
    // else but scratch vregs nothing reads), by vreg in order; complete
    // groups by their last definition
    Vec<std::pair<u32, u32>> defs, grp;
    for (u32 k = 0; k < is.n; k++) {
      if (!real(is[k]) || !is[k].nd || !isVreg(is[k].r[0]) || !hoisted[is[k].r[0] - VREG0])
        continue;
      ops(is[k]);
      bool only = true;
      for (u32 d : ds)
        only &= d == is[k].r[0] || (isVreg(d) && ndef[d - VREG0] == 1 && !nuse[d - VREG0]);
      if (only)
        defs.push(std::make_pair(is[k].r[0] - VREG0, k));
    }
    msort(defs, [](const std::pair<u32, u32>& a, const std::pair<u32, u32>& b) {
      return a.first < b.first || (a.first == b.first && a.second < b.second);
    });
    for (u32 j = 0, e; j < defs.n; j = e) {
      for (e = j; e < defs.n && defs[e].first == defs[j].first;)
        e++;
      if (e - j == ndef[defs[j].first])
        grp.push(std::make_pair(j, e - j));
    }
    msort(grp, [&](const std::pair<u32, u32>& a, const std::pair<u32, u32>& b) {
      return defs[a.first + a.second - 1].second < defs[b.first + b.second - 1].second;
    });
    // open addressing over the groups' hashes
    u32 cap = 16;
    while (cap < 2 * grp.n)
      cap *= 2;
    Vec<u32> table;
    table.resize(cap);
    table.fill(MULTI);
    Vec<u8> drop;
    drop.resize(is.n);
    drop.fill(0);
    bool any = false;
    for (u32 g = 0; g < grp.n; g++) {
      auto [ga, na] = grp[g];
      u32 x = defs[ga].first;
      u64 hv = 1469598103934665603ull;
      for (u32 j = 0; j < na; j++) {
        const MInst& m = is[defs[ga + j].second];
        u64 parts[] = {m.op, (u64)m.imm, m.sym, m.aux, m.flags, m.nu};
        for (u64 p : parts)
          hv = (hv ^ p) * 1099511628211ull;
        for (u32 r = m.nd; r < (u32)m.nd + m.nu; r++) {
          u32 v = m.r[r];
          hv = (hv ^ (v == x + VREG0 ? ~0ull : isVreg(v) ? (u64)rep(v - VREG0) << 9 | 1
                                                         : v)) *
               1099511628211ull;
        }
      }
      u32 s = (u32)(hv ^ hv >> 32) & (cap - 1);
      for (; table[s] != MULTI; s = (s + 1) & (cap - 1)) {
        auto [gb, nb2] = grp[table[s]];
        u32 y = defs[gb].first;
        bool eq = na == nb2 && f.vclass[x] == f.vclass[y] && sub(x) == sub(y);
        for (u32 j = 0; eq && j < na; j++)
          eq = same(is[defs[ga + j].second], x + VREG0, is[defs[gb + j].second], y + VREG0);
        if (eq)
          break;
      }
      if (table[s] == MULTI) {
        table[s] = g;
        continue;
      }
      canon[x] = defs[grp[table[s]].first].first;
      for (u32 j = 0; j < na; j++)
        drop[defs[ga + j].second] = 1;
      any = true;
    }
    if (!any)
      return;
    u32 w = 0;
    for (u32 k = 0; k < is.n; k++)
      if (!drop[k])
        is[w++] = is[k];
    is.resize(w);
  }

  // the merged vregs' reads take their representatives
  void rename() {
    for (MBlock& mb : f.blocks)
      for (MInst& m : mb.insts) {
        if (!real(m)) {
          for (u32 k = 0; k < dbgPieces(m); k++)
            if (dbgKind(m, k) == DK_REG && isVreg(m.r[k]))
              m.r[k] = rep(m.r[k] - VREG0) + VREG0;
          continue;
        }
        for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++)
          if (isVreg(m.r[j]))
            m.r[j] = rep(m.r[j] - VREG0) + VREG0;
      }
  }

  void run() {
    prepare();
    liveness();
    // natural loops: the blocks reaching a back edge to a dominating header
    // (Muchnick 1997, 7.4), the loops of one header merged
    Vec<Vec<u32>> loops;
    Vec<u32> heads, mark, work;
    mark.resize(nb);
    mark.fill(MULTI);
    for (u32 h = 0; h < nb; h++) {
      work.clear();
      for (u32 p : preds[h])
        if (idom[p] >= 0 && dominates(h, p))
          work.push(p);
      if (!work.n)
        continue;
      Vec<u32>& body = loops.add();
      heads.push(h);
      body.push(h);
      mark[h] = h;
      while (work.n) {
        u32 b = work.back();
        work.pop();
        if (mark[b] == h)
          continue;
        mark[b] = h;
        body.push(b);
        for (u32 p : preds[b])
          if (mark[p] != h && idom[p] >= 0)
            work.push(p);
      }
    }
    // innermost first: an inner loop's body is a part of the outer one's
    Vec<u32> order;
    for (u32 k = 0; k < loops.n; k++)
      order.push(k);
    msort(order, [&](u32 a, u32 b) { return loops[a].n < loops[b].n; });
    bool any = false, moved = false;
    for (u32 k : order) {
      // outer loops see the live ranges of what moved out of inner ones
      if (moved)
        liveness();
      moved = hoist(heads[k], loops[k]);
      any |= moved;
    }
    if (!any)
      return;
    for (u32 b = 0; b < nb; b++)
      if (into[b])
        number(b);
    rename();
  }
};

}  // namespace

void hoistInvariants(MFunc& f, Target& T) {
  if (f.blocks.n < 2)
    return;
  Licm(f, T).run();
}
