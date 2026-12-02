// rivr - variable locations across blocks for debug info
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// After register allocation and frame layout, a location from an OP_DBG
// marker holds until its register is written or clobbered by a call, then
// it continues in a register the value was copied to, if any.
// A forward dataflow carries locations into blocks whose predecessors all
// agree. The result is explicit: markers at block starts and unavailable
// markers where a location ends, so emission only follows them in order.
#include "codegen/target.h"

namespace {

const u32 NOREG = UINT32_MAX;

struct DLoc {
  u32 aux = 0;
  u32 r[2] = {0, 0};
  u32 alt[2] = {NOREG, NOREG};  // register holding a copy of the piece
  i64 imm = 0;
  i32 coff = 0;
  bool same(const DLoc& o) const {
    return aux == o.aux && r[0] == o.r[0] && r[1] == o.r[1] && imm == o.imm && coff == o.coff;
  }
  bool operator==(const DLoc& o) const { return same(o) && alt[0] == o.alt[0] && alt[1] == o.alt[1]; }
  u32 pieces() const { return (aux >> 8) & 3; }
  bool live() const { return pieces() > 0; }
  bool reg(u32 k) const { return ((aux >> (4 * k)) & 15) == DK_REG; }
};

DLoc of(const MInst& m) {
  DLoc l;
  l.aux = m.aux;
  l.r[0] = m.r[0];
  l.r[1] = m.r[1];
  l.imm = m.imm;
  l.coff = m.coff;
  return l;
}

MInst marker(u32 var, const DLoc& l, const MInst& at) {
  MInst m;
  m.op = OP_DBG;
  m.flags = MF_DBG;
  m.sym = var;
  m.aux = l.aux;
  m.r[0] = l.r[0];
  m.r[1] = l.r[1];
  m.imm = l.imm;
  m.coff = l.coff;
  m.line = at.line;
  m.file = at.file;
  m.site = at.site;
  return m;
}

struct Flow {
  MFunc& f;
  Target& T;
  u32 nv = 0;
  Vec<u32> uses, defs;

  Flow(MFunc& fn, Target& t) : f(fn), T(t) {}

  bool defined(u32 r) {
    for (u32 d : defs)
      if (d == r)
        return true;
    return false;
  }

  // Locations changed by instruction m, the variables are returned in moved.
  // A call ends caller saved locations before it: unwinding cannot recover
  // them for the caller's frame, which is looked up at the call. Written
  // registers end after the instruction.
  void kill(const MInst& m, Vec<DLoc>& st, Vec<u32>* moved, bool beforeInst) {
    uses.clear();
    defs.clear();
    bool clob;
    T.operands(m, uses, defs, clob);
    if (beforeInst && !clob)
      return;
    u32 cd = NOREG, cs = NOREG;
    if (!beforeInst && !T.isCopy(m, cd, cs))
      cd = cs = NOREG;
    for (u32 v = 0; v < nv; v++) {
      DLoc& l = st[v];
      if (!l.live())
        continue;
      bool dead = false, changed = false;
      for (u32 k = 0; k < l.pieces(); k++) {
        if (!l.reg(k))
          continue;
        auto gone = [&](u32 r) { return beforeInst ? T.ri.callerSaved.has(r) : defined(r); };
        if (l.alt[k] != NOREG && gone(l.alt[k]))
          l.alt[k] = NOREG;
        if (gone(l.r[k])) {
          if (l.alt[k] == NOREG)
            dead = true;
          else {
            l.r[k] = l.alt[k];
            l.alt[k] = NOREG;
            changed = true;
          }
        }
        if (!dead && l.r[k] == cs && cd != cs && l.alt[k] == NOREG)
          l.alt[k] = cd;
      }
      if (dead)
        l = DLoc();
      if ((dead || changed) && moved)
        moved->push(v);
    }
  }

  void transfer(MBlock& b, Vec<DLoc>& st) {
    for (MInst& m : b.insts) {
      if (m.flags & MF_DBG) {
        st[m.sym] = of(m);
        continue;
      }
      kill(m, st, nullptr, true);
      kill(m, st, nullptr, false);
    }
  }

  // A marker for a register defined by a copy moves in front of the copy
  // and names its source, the destination then becomes the alternative.
  void hoist(MBlock& b) {
    for (u32 i = 0; i < b.insts.n; i++) {
      MInst m = b.insts[i];
      if (!(m.flags & MF_DBG) || dbgPieces(m) != 1 || dbgKind(m, 0) != DK_REG)
        continue;
      for (u32 j = i; j-- > 0;) {
        const MInst& c = b.insts[j];
        if (c.flags & MF_DBG) {
          if (c.sym == m.sym)
            break;
          continue;
        }
        uses.clear();
        defs.clear();
        bool clob;
        T.operands(c, uses, defs, clob);
        if (!defined(m.r[0])) {
          if (clob && T.ri.callerSaved.has(m.r[0]))
            break;
          continue;
        }
        u32 d, s;
        if (T.isCopy(c, d, s) && d == m.r[0] && s != d) {
          m.r[0] = s;
          b.insts.erase(i);
          b.insts.insert(j, m);
        }
        break;
      }
    }
  }

  void run() {
    for (MBlock& b : f.blocks)
      for (MInst& m : b.insts)
        if ((m.flags & MF_DBG) && m.sym + 1 > nv)
          nv = m.sym + 1;
    if (!nv)
      return;
    for (MBlock& b : f.blocks)
      hoist(b);
    u32 nb = f.blocks.n;
    Vec<Vec<u32>> preds;
    preds.resize(nb);
    for (u32 b = 0; b < nb; b++)
      for (u32 s : f.blocks[b].succs)
        preds[s].push(b);
    Vec<Vec<DLoc>> in, out;
    in.resize(nb);
    out.resize(nb);
    Vec<u8> done;
    done.resize(nb);
    for (u32 b = 0; b < nb; b++) {
      in[b].resize(nv);
      out[b].resize(nv);
    }
    for (bool changed = true; changed;) {
      changed = false;
      for (u32 b = 0; b < nb; b++) {
        Vec<DLoc> st;
        st.resize(nv);
        bool first = true;
        if (b)
          for (u32 p : preds[b]) {
            if (!done[p])
              continue;
            for (u32 v = 0; v < nv; v++) {
              if (first)
                st[v] = out[p][v];
              else if (!st[v].same(out[p][v]))
                st[v] = DLoc();
              else
                for (u32 k = 0; k < 2; k++)
                  if (st[v].alt[k] != out[p][v].alt[k])
                    st[v].alt[k] = NOREG;
            }
            first = false;
          }
        // a predecessor not processed yet must not widen the state later
        for (u32 p : preds[b])
          if (!done[p])
            for (u32 v = 0; v < nv; v++)
              st[v] = DLoc();
        for (u32 v = 0; v < nv; v++)
          in[b][v] = st[v];
        transfer(f.blocks[b], st);
        bool diff = !done[b];
        for (u32 v = 0; v < nv && !diff; v++)
          diff = !(out[b][v] == st[v]);
        if (diff) {
          for (u32 v = 0; v < nv; v++)
            out[b][v] = st[v];
          done[b] = 1;
          changed = true;
        }
      }
    }
    // make the result explicit in the instruction stream
    for (u32 b = 0; b < nb; b++) {
      MBlock& mb = f.blocks[b];
      Vec<MInst> res;
      Vec<DLoc> st;
      st.resize(nv);
      MInst first = mb.insts.n ? mb.insts[0] : MInst();
      for (u32 v = 0; v < nv; v++) {
        st[v] = in[b][v];
        if (st[v].live())
          res.push(marker(v, st[v], first));
      }
      Vec<u32> moved;
      for (MInst& m : mb.insts) {
        if (m.flags & MF_DBG) {
          res.push(m);
          st[m.sym] = of(m);
          continue;
        }
        moved.clear();
        kill(m, st, &moved, true);
        for (u32 v : moved)
          res.push(marker(v, st[v], m));
        res.push(m);
        moved.clear();
        kill(m, st, &moved, false);
        for (u32 v : moved)
          res.push(marker(v, st[v], m));
      }
      mb.insts = std::move(res);
    }
  }
};

}  // namespace

void debugLocations(MFunc& f, Target& T) {
  Flow fl(f, T);
  fl.run();
}
