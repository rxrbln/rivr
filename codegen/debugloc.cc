// rivr - variable locations across blocks for debug info
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// After register allocation, frame layout and block placement, a location from
// an OP_DBG marker holds until its register is written or clobbered by a call,
// then it continues in a register the value was copied to, if any.
// A forward dataflow, one variable at a time over the blocks it reaches,
// carries locations into blocks whose predecessors all agree. The result are
// markers where a variable's location changes in the order of the code, so
// emission only follows them.
#include "codegen/cfg.h"
#include "codegen/spill.h"
#include "codegen/target.h"

namespace {

const u32 NOREG = UINT32_MAX;
const u32 DBG_SPILL_KILL = UINT32_MAX;

struct DLoc {
  u32 aux = 0;
  u32 r[DBG_PIECES] = {0, 0};
  u32 alt[DBG_PIECES] = {NOREG, NOREG};  // register holding a copy of the piece
  i64 imm = 0;
  i32 coff = 0;
  bool same(const DLoc& o) const {
    return aux == o.aux && r[0] == o.r[0] && r[1] == o.r[1] && imm == o.imm && coff == o.coff;
  }
  bool operator==(const DLoc& o) const { return same(o) && alt[0] == o.alt[0] && alt[1] == o.alt[1]; }
  u32 pieces() const { return dbgPieces(aux); }
  bool live() const { return pieces() > 0; }
  bool reg(u32 k) const { return dbgKind(aux, k) == DK_REG; }
};

DLoc of(const MInst& m) {
  DLoc l;
  if (!dbgPieces(m))
    return l;
  l.aux = m.aux & ~DBG_ARG;
  l.r[0] = m.r[0];
  l.r[1] = m.r[1];
  l.imm = m.imm;
  l.coff = m.coff;
  return l;
}

MInst marker(u32 var, const DLoc& l) {
  MInst m;
  m.op = OP_DBG;
  m.flags = MF_DBG;
  m.sym = var;
  m.aux = l.aux;
  m.r[0] = l.r[0];
  m.r[1] = l.r[1];
  m.imm = l.imm;
  m.coff = l.coff;
  return m;
}

// a variable's location from a place on: 2 p before the instruction p of the
// function, 2 p + 1 after it
struct Mark {
  u32 var, at;
  DLoc loc;
};

struct Flow {
  MFunc& f;
  Target& T;
  Vec<u32> base;  // by block: its first instruction's number, and their count
  Vec<const MInst*> insts;
  // where a location may end or gain a copy, ascending: by register its writes
  // and the copies from it, by slot its writes, the instructions that clobber
  Vec<u32> regAt[NPHYS], clobAt;
  Vec<Vec<u32>> slotAt;
  Vec<Mark> marks, res;
  Vec<u32> uses, defs;

  Flow(MFunc& fn, Target& t) : f(fn), T(t) {}

  bool defined(u32 r) {
    for (u32 d : defs)
      if (T.ri.overlaps(d, r))
        return true;
    return false;
  }
  bool clobbered(const RegSet& kept, u32 r) {
    if (T.ri.hasAny(kept, r))
      return false;
    return T.ri.hasAny(T.ri.callerSaved, r) || T.ri.hasAny(T.ri.vecClobbered, r);
  }

  void collect() {
    slotAt.resize(f.slots.n);
    for (const MBlock& b : f.blocks) {
      base.push(insts.n);
      for (const MInst& m : b.insts) {
        u32 p = insts.n;
        insts.push(&m);
        if (m.flags & MF_DBG) {
          if (m.op == OP_SAFEPOINT)
            continue;
          if (m.sym == DBG_SPILL_KILL)
            slotAt[m.r[0]].push(p);
          else
            marks.push(Mark{m.sym, 2 * p, of(m)});
          continue;
        }
        if (m.op == OP_TABLE)
          continue;
        uses.clear();
        defs.clear();
        bool clob;
        instOperands(T, f, m, uses, defs, clob);
        if (clob)
          clobAt.push(p);
        auto at = [&](u32 r) {
          if (r < NPHYS && (!regAt[r].n || regAt[r].back() != p))
            regAt[r].push(p);
        };
        for (u32 d : defs) {
          at(d);
          if (d < NPHYS)
            for (u32 a : T.ri.alias[d])
              at(a);
        }
        u32 cd, cs;
        if (!m.pred && T.isCopy(m, cd, cs))
          at(cs);
      }
    }
    base.push(insts.n);
  }

  // l over instruction m, before it or after: whether the location changed. A
  // call ends caller saved locations before it: unwinding cannot recover them
  // for the caller's frame, which is looked up at the call
  bool step(const MInst& m, DLoc& l, bool beforeInst) {
    uses.clear();
    defs.clear();
    bool clob;
    instOperands(T, f, m, uses, defs, clob);
    if (beforeInst && !clob)
      return false;
    u32 cd = NOREG, cs = NOREG;
    if (!beforeInst && (m.pred || !T.isCopy(m, cd, cs)))
      cd = cs = NOREG;
    RegSet kept = clob ? (f.callKnown ? callPreservedOf(f, m, T.ri.directCall) : f.callPreserved) : RegSet{};
    bool changed = false;
    for (u32 k = 0; k < l.pieces(); k++) {
      if (!l.reg(k))
        continue;
      auto gone = [&](u32 r) { return beforeInst ? clobbered(kept, r) : !(clob && T.ri.hasAny(kept, r)) && defined(r); };
      if (l.alt[k] != NOREG && gone(l.alt[k]))
        l.alt[k] = NOREG;
      if (gone(l.r[k])) {
        if (l.alt[k] == NOREG) {
          l = DLoc();
          return true;
        }
        l.r[k] = l.alt[k];
        l.alt[k] = NOREG;
        changed = true;
      }
      // the newest copy, whatever the input's alternative: keeps the transfer monotone
      if (l.r[k] == cs && cd != cs)
        l.alt[k] = cd;
    }
    return changed;
  }

  u32 blockOf(u32 p) const { return (u32)(std::lower_bound(base.p, base.p + base.n, p + 1) - base.p) - 1; }
  static u32 next(const Vec<u32>& at, u32 p, u32 end) {
    const u32* q = std::lower_bound(at.p, at.p + at.n, p);
    return q < at.p + at.n && *q < end ? *q : end;
  }
  // the first instruction from p on that may change l
  u32 event(const DLoc& l, u32 p, u32 end) {
    for (u32 k = 0; k < l.pieces(); k++)
      if (l.reg(k)) {
        end = next(clobAt, p, end);
        end = next(regAt[l.r[k]], p, end);
        if (l.alt[k] != NOREG)
          end = next(regAt[l.alt[k]], p, end);
      } else if (dbgKind(l.aux, k) == DK_SPILL) {
        end = next(slotAt[l.r[k]], p, end);
      }
    return end;
  }

  // l over block b with the marks from mk on, the changes to put
  template <class F>
  void transfer(u32 b, DLoc& l, const Mark* mk, const Mark* mend, F&& put) {
    u32 p = base[b], end = base[b + 1];
    while (mk < mend && mk->at < 2 * p)
      mk++;
    for (;;) {
      u32 stop = mk < mend && mk->at < 2 * end ? mk->at / 2 : end;
      u32 e = l.live() ? event(l, p, stop) : stop;
      if (e == stop) {
        if (stop == end)
          return;
        l = mk->loc;
        put(mk->at, l);
        mk++;
        p = stop;
        continue;
      }
      const MInst& m = *insts[e];
      if (m.flags & MF_DBG) {
        l = DLoc();
        put(2 * e, l);
      } else {
        if (step(m, l, true))
          put(2 * e, l);
        if (l.live() && step(m, l, false))
          put(2 * e + 1, l);
      }
      p = e + 1;
    }
  }

  // A marker behind a copy to its register moves in front of the copy and
  // names its source, the destination then becomes the alternative.
  void hoist() {
    for (Mark& k : marks) {
      if (k.loc.pieces() != 1 || !k.loc.reg(0))
        continue;
      u32 p = k.at / 2, lo = base[blockOf(p)];
      while (p-- > lo && (insts[p]->flags & MF_DBG) && insts[p]->sym != k.var) {
      }
      if (p == lo - 1 || (insts[p]->flags & MF_DBG))
        continue;
      const MInst& c = *insts[p];
      u32 d, s;
      if (c.op != OP_TABLE && !c.pred && T.isCopy(c, d, s) && d == k.loc.r[0] && s != d) {
        k.loc.r[0] = s;
        k.at = 2 * p;
      }
    }
  }

  // A parameter's marker names a copy or extension of its argument: from the
  // function's start on the argument's register holds it.
  void entryMark(u32 end) {
    Mark k = Mark{insts[end]->sym, insts[0]->op == T.ri.entry ? 2u : 0u, of(*insts[end])};
    for (u32 q = 0; q < k.loc.pieces(); q++) {
      u32 r = k.loc.reg(q) ? k.loc.r[q] : NOREG;
      for (u32 p = end; p-- > 0;) {
        const MInst& m = *insts[p];
        if (m.flags & MF_DBG)
          continue;
        if (dbgKind(k.loc.aux, q) == DK_SPILL && r == NOREG) {
          if ((m.flags & MF_FRAME) && m.sym == k.loc.r[q] && spillStoreReg(m) >= 0)
            r = (u32)spillStoreReg(m);
          continue;
        }
        uses.clear();
        defs.clear();
        bool clob;
        instOperands(T, f, m, uses, defs, clob);
        if (clob || r == NOREG)
          return;
        // the pseudo instruction that defines the argument registers
        if (m.op == T.ri.entry)
          break;
        if (defined(r)) {
          SchedInfo si;
          T.schedInfo(m, si);
          if (m.nd != 1 || m.nu != 1 || m.r[0] != r || si.load)
            return;
          r = m.r[1];
        }
      }
      if (r == NOREG)
        return;
      k.loc.aux = (k.loc.aux & ~(15u << (4 * q))) | DK_REG << (4 * q);
      k.loc.r[q] = r;
    }
    if (k.loc.live())
      marks.push(k);
  }

  void run() {
    collect();
    if (!marks.n)
      return;
    hoist();
    for (u32 p = 0; p < base[1]; p++)
      if ((insts[p]->flags & MF_DBG) && (insts[p]->aux & DBG_ARG))
        entryMark(p);
    msort(marks, [](const Mark& a, const Mark& b) { return a.var != b.var ? a.var < b.var : a.at < b.at; });
    u32 nb = f.blocks.n;
    const Preds& preds = blockPreds(f);
    Vec<u8> reached;
    reached.resize(nb);
    Vec<u32> work;
    auto reach = [&](u32 b) {
      if (!reached[b]) {
        reached[b] = 1;
        work.push(b);
      }
    };
    reach(0);
    while (work.n) {
      u32 b = work.back();
      work.n--;
      for (u32 s : f.blocks[b].succs)
        reach(s);
    }
    // of the current variable: the blocks it reached, their states at the ends
    Vec<DLoc> in, out;
    in.resize(nb);
    out.resize(nb);
    Vec<u8> seen;
    seen.resize(nb);
    Vec<u32> blocks;
    Vec<u64> pending;
    pending.resize(nb / 64 + 1);
    u32 npend = 0;
    auto pend = [&](u32 b) {
      u64 bit = 1ull << (b & 63);
      npend += !(pending[b / 64] & bit);
      pending[b / 64] |= bit;
    };
    for (u32 k0 = 0, k1; k0 < marks.n; k0 = k1) {
      for (k1 = k0; k1 < marks.n && marks[k1].var == marks[k0].var;)
        k1++;
      const Mark *mk = marks.p + k0, *mend = marks.p + k1;
      blocks.clear();
      for (const Mark* k = mk; k < mend; k++) {
        u32 b = blockOf(k->at / 2);
        if (reached[b])
          pend(b);
      }
      // first the predecessors not reached so far are left out, then they
      // have no location: the greatest solution
      for (bool all : {false, true}) {
        if (all)
          for (u32 b : blocks)
            for (u32 p : preds[b])
              if (reached[p] && !seen[p])
                pend(b);
        while (npend)
          for (u32 w = 0; w < pending.n; w++)
            while (pending[w]) {
              u32 b = w * 64 + (u32)__builtin_ctzll(pending[w]);
              pending[w] &= pending[w] - 1;
              npend--;
              DLoc st;
              bool first = true;
              if (b)
                for (u32 p : preds[b]) {
                  if (!seen[p] && (!all || !reached[p]))
                    continue;
                  const DLoc o = seen[p] ? out[p] : DLoc();
                  if (first)
                    st = o;
                  else if (!st.same(o))
                    st = DLoc();
                  else
                    for (u32 k = 0; k < countof(st.alt); k++)
                      if (st.alt[k] != o.alt[k])
                        st.alt[k] = NOREG;
                  first = false;
                }
              if (seen[b] && in[b] == st)
                continue;
              in[b] = st;
              transfer(b, st, mk, mend, [](u32, const DLoc&) {});
              if (seen[b] && out[b] == st)
                continue;
              out[b] = st;
              if (!seen[b]) {
                seen[b] = 1;
                blocks.push(b);
              }
              for (u32 s : f.blocks[b].succs)
                if (st.live() || seen[s])
                  pend(s);
            }
      }
      msort(blocks, [](u32 a, u32 b) { return a < b; });
      u32 var = mk->var, after = 0;
      DLoc cur;
      auto put = [&](u32 at, const DLoc& l) {
        if (res.n && res.back().var == var && res.back().at == at)
          res.back().loc = l;
        else if (!l.same(cur))
          res.push(Mark{var, at, l});
        cur = l;
      };
      for (u32 b : blocks) {
        if (b != after)
          put(2 * base[after], DLoc());
        put(2 * base[b], in[b]);
        DLoc st = in[b];
        transfer(b, st, mk, mend, put);
        after = b + 1;
        seen[b] = 0;
      }
      if (after < nb)
        put(2 * base[after], DLoc());
    }
    msort(res, [](const Mark& a, const Mark& b) { return a.at < b.at; });
    const Mark* r = res.p;
    u32 p = 0;
    for (MBlock& b : f.blocks) {
      Vec<MInst> is;
      is.reserve(b.insts.n);
      auto upTo = [&](u32 at) {
        for (; r < res.p + res.n && r->at <= at; r++)
          is.push(marker(r->var, r->loc));
      };
      // a jump table begins its block: markers behind it
      bool table = b.insts.n && b.insts[0].op == OP_TABLE;
      for (const MInst& m : b.insts) {
        if (!table)
          upTo(2 * p);
        if (!(m.flags & MF_DBG) || m.op == OP_SAFEPOINT)
          is.push(m);
        p++;
        if (!table)
          upTo(2 * p - 1);
      }
      if (b.insts.n)
        upTo(2 * p - 1);
      b.insts = std::move(is);
    }
  }
};

static bool isSpillWrite(Target& T, const MInst& m) {
  if (isSpillLoad(m))
    return false;
  SchedInfo si;
  T.schedInfo(m, si);
  return !si.load || si.store;
}

}  // namespace

void markSpillWrites(MFunc& f, Target& T) {
  if (!f.slots.n)
    return;
  Vec<u8> hasDbg;
  hasDbg.resize(f.slots.n);
  bool any = false;
  for (const MBlock& b : f.blocks)
    for (const MInst& m : b.insts)
      if ((m.flags & MF_DBG) && m.op == OP_DBG)
        for (u32 k = 0; k < dbgPieces(m); k++)
          if (dbgKind(m, k) == DK_SPILL && m.r[k] < f.slots.n) {
            hasDbg[m.r[k]] = 1;
            any = true;
          }
  if (!any)
    return;
  for (MBlock& b : f.blocks) {
    bool hit = false;
    for (const MInst& m : b.insts)
      if (!(m.flags & MF_DBG) && (m.flags & MF_FRAME) && m.sym < f.slots.n && hasDbg[m.sym]) {
        hit = true;
        break;
      }
    if (!hit)
      continue;
    Vec<MInst> out;
    out.reserve(b.insts.n + 4);
    for (const MInst& m : b.insts) {
      out.push(m);
      if (!(m.flags & MF_DBG) && (m.flags & MF_FRAME) && m.sym < f.slots.n && hasDbg[m.sym] && isSpillWrite(T, m)) {
        MInst k;
        k.op = OP_DBG;
        k.flags = MF_DBG;
        k.sym = DBG_SPILL_KILL;
        k.r[0] = m.sym;
        k.line = m.line;
        k.file = m.file;
        k.site = m.site;
        out.push(k);
        f.hasDbg = true;
      }
    }
    b.insts = std::move(out);
  }
}

void debugLocations(MFunc& f, Target& T) {
  Flow fl(f, T);
  fl.run();
}
