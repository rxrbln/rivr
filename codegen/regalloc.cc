// rivr - target independent linear scan register allocation
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Instruction i has use position 2i and def position 2i+1. Each vreg gets an
// interval of live ranges with holes, from block liveness (Wimmer and Franz:
// "Linear Scan Register Allocation on SSA Form"), without splitting: a vreg
// lives in one register or in its spill slot. Physical registers used for
// calling convention moves and clobbered by calls form fixed ranges. Copies
// make their operands prefer the same register, spill choice weighs uses by
// loop depth. Spilled vregs are accessed through reserved scratch registers;
// a vreg whose only definition loads a constant is rematerialized instead
// (Briggs, Cooper and Torczon 1992): no slot, the load again at each use,
// so it costs a quarter of its weight to spill. Targets with few registers
// allocate a class's scratch registers too: its spilled vregs are rewritten
// into short-lived temporaries and the scan runs again (spill everywhere,
// iterated: Chaitin 1982, Poletto and Sarkar 1999). A temporary that later
// instructions read again competes as a value and goes back to memory for
// one per instruction; the scratch registers are reserved only if one of
// those cannot get a register. They also restrict
// vregs to a subset of their class (byte registers of i386). Classes may
// share registers (x86 xmm, AArch64 v: floats and vectors); the spill hooks
// get the vreg's class, slots its size (vectors: the unit's width).
#include <algorithm>
#include <cmath>
#include "codegen/cfg.h"
#include "codegen/frame.h"
#include "codegen/spill.h"
#include "codegen/target.h"

namespace {

const u32 NONE = UINT32_MAX;

template <class Less>
static inline u32 lowerBoundIdx(u32 lo, u32 hi, Less&& less) {
  while (lo < hi) {
    u32 mid = lo + ((hi - lo) >> 1);
    if (less(mid))
      lo = mid + 1;
    else
      hi = mid;
  }
  return lo;
}

// the same, faster where the bound is near lo
template <class Less>
static inline u32 gallopIdx(u32 lo, u32 hi, Less&& less) {
  u32 step = 1;
  for (; step <= hi - lo && less(lo + step - 1); step *= 2)
    lo += step;
  return lowerBoundIdx(lo, step <= hi - lo ? lo + step - 1 : hi, less);
}

struct Range {
  u32 s, e;
};

static RIVR_NOINLINE void sortRanges(Range* p, u32 m) {
  // liveness pushes ranges in reverse block/inst order, so descending is common
  if (p[0].s > p[m - 1].s)
    for (u32 lo = 0, hi = m - 1; lo < hi; lo++, hi--)
      std::swap(p[lo], p[hi]);
  if (m <= 32) {
    for (u32 i = 1; i < m; i++) {
      Range x = p[i];
      if (x.s >= p[i - 1].s)
        continue;
      u32 j = i;
      while (j && p[j - 1].s > x.s) {
        p[j] = p[j - 1];
        j--;
      }
      p[j] = x;
    }
    return;
  }
  bool sorted = true;
  for (u32 i = 1; i < m; i++)
    if (p[i].s < p[i - 1].s) {
      sorted = false;
      break;
    }
  if (!sorted)
    msortBytes(
        p, m, sizeof(Range),
        [](const void* x, const void* y, void*) -> bool { return ((const Range*)x)->s < ((const Range*)y)->s; },
        nullptr);
}

// sorted, disjoint ranges
struct Ranges {
  static constexpr bool relocatable = true;
  Range inl[4];
  u32 n = 0;
  Vec<Range> ext;
  const Range* data() const { return ext.n ? ext.p : inl; }
  Range* data() { return ext.n ? ext.p : inl; }
  const Range& operator[](u32 i) const { return data()[i]; }
  Range& operator[](u32 i) { return data()[i]; }
  inline void clear() {
    n = 0;
    ext.n = 0;
  }
  RIVR_NOINLINE void trim(u32 maxBytes = 4096) {
    n = 0;
    if ((size_t)ext.cap * sizeof(Range) > maxBytes)
      ext.reset();
    else
      ext.clear();
  }
  [[gnu::noinline]] void pushSlow(Range x) {
    if (!ext.n) {
      ext.reserve(countof(inl) * 2);
      for (u32 k = 0; k < n; k++)
        ext.push(inl[k]);
    }
    ext.push(x);
    n = ext.n;
  }
  inline void push(Range x) {
    if (n) {
      Range& last = (ext.n ? ext.p : inl)[n - 1];
      if (x.s <= last.e + 1 && last.s <= x.e + 1) {
        if (x.s < last.s)
          last.s = x.s;
        if (x.e > last.e)
          last.e = x.e;
        return;
      }
    }
    if (!ext.n && n < countof(inl)) {
      inl[n++] = x;
      return;
    }
    pushSlow(x);
  }
  [[gnu::noinline]] void finish() {
    if (n <= 1)
      return;
    if (!ext.n) {
      if (n == 2) {
        if (inl[1].s < inl[0].s) {
          Range tmp = inl[0];
          inl[0] = inl[1];
          inl[1] = tmp;
        }
        if (inl[1].s <= inl[0].e + 1) {
          if (inl[1].e > inl[0].e)
            inl[0].e = inl[1].e;
          n = 1;
        }
        return;
      }
      sortRanges(inl, n);
      u32 k = 0;
      for (u32 i = 0; i < n; i++) {
        if (k && inl[i].s <= inl[k - 1].e + 1) {
          if (inl[i].e > inl[k - 1].e)
            inl[k - 1].e = inl[i].e;
        } else
          inl[k++] = inl[i];
      }
      n = k;
      return;
    }
    Range* p = ext.p;
    u32 m = ext.n;
    sortRanges(p, m);
    u32 k = 0;
    for (u32 i = 0; i < m; i++) {
      if (k && p[i].s <= p[k - 1].e + 1) {
        if (p[i].e > p[k - 1].e)
          p[k - 1].e = p[i].e;
      } else
        p[k++] = p[i];
    }
    if (k <= countof(inl)) {
      for (u32 i = 0; i < k; i++)
        inl[i] = p[i];
      ext.clear();
      n = k;
    } else {
      ext.n = k;
      n = k;
    }
  }
  u32 start() const { return data()[0].s; }
  u32 end() const { return data()[n - 1].e; }
  [[gnu::noinline]] bool covers(u32 p) const {
    const Range* rp = data();
    u32 lo = lowerBoundIdx(0, n, [&](u32 m) { return rp[m].e < p; });
    return lo < n && rp[lo].s <= p;
  }
  // first position both cover, NONE if disjoint
  inline u32 intersect(const Ranges& o) const {
    const Range *rp = data(), *op = o.data();
    if (!n || !o.n || rp[n - 1].e < op[0].s || op[o.n - 1].e < rp[0].s)
      return NONE;
    if (n == 1 && o.n == 1)
      return rp[0].s > op[0].s ? rp[0].s : op[0].s;
    u32 cur = 0;
    return intersectFromSlow(o, cur);
  }
  // first position both cover from o[cur] onward (below limit), advancing cur past ranges ending before r[0].s
  inline u32 intersectFrom(const Ranges& o, u32& cur, u32 limit = NONE) const {
    u32 on = o.n;
    if (cur >= on)
      return NONE;
    const Range *rp = data(), *op = o.data();
    u32 s0 = rp[0].s;
    Range b = op[cur];
    if (b.e < s0) {
      if (cur + 1 < on && op[cur + 1].e >= s0) {
        b = op[++cur];
      } else if (cur + 2 < on && op[cur + 2].e >= s0) {
        cur += 2;
        b = op[cur];
      } else
        return intersectFromSlow(o, cur, limit);
    }
    if (rp[n - 1].e < b.s || b.s >= limit)
      return NONE;
    if (b.s <= rp[0].e) {
      u32 hit = s0 > b.s ? s0 : b.s;
      return hit < limit ? hit : NONE;
    }
    if (n == 1)
      return NONE;
    return intersectFromSlow(o, cur, limit);
  }
  [[gnu::noinline]] u32 intersectFromSlow(const Ranges& o, u32& cur, u32 limit = NONE) const {
    const Range *rp = data(), *op = o.data();
    cur = gallopIdx(cur, o.n, [&](u32 m) { return op[m].e < rp[0].s; });
    for (u32 i = 0, j = cur; j < o.n && op[j].s < limit;) {
      i = gallopIdx(i, n, [&](u32 m) { return rp[m].e < op[j].s; });
      if (i == n || rp[i].s >= limit)
        return NONE;
      if (rp[i].s <= op[j].e)
        return rp[i].s > op[j].s ? rp[i].s : op[j].s;
      j = gallopIdx(j, o.n, [&](u32 m) { return op[m].e < rp[i].s; });
    }
    return NONE;
  }
};

// The live ranges of the values in a register, ascending: no two overlap. The scan adds and removes near its position: those
// that ended before it are in past, and where they were is the room that others move into.
struct Occupied {
  struct Held {
    u32 s, e, y;
  };
  Vec<Held> v, past;
  u32 cur;               // v's first range
  u32 hinted[RC_COUNT];  // values with copy partners that did not end, by class
  // the next that meets one of r's ranges, from the j-th and r's i-th on
  bool next(const Ranges& r, u32& i, u32& j) const {
    const Range* rp = r.data();
    for (;;) {
      j = gallopIdx(j, v.n, [&](u32 m) { return v[m].e < rp[i].s; });
      if (j >= v.n || v[j].s <= rp[i].e)
        return j < v.n;
      i = gallopIdx(i, r.n, [&](u32 m) { return rp[m].e < v[j].s; });
      if (i >= r.n)
        return false;
    }
  }
  bool meets(const Ranges& r) const {
    u32 i = 0, j = cur;
    return j < v.n && v[j].s <= r.end() && next(r, i, j);
  }
  void add(const Ranges& r, u32 y) {
    if (cur < r.n) {
      u32 n = v.n - cur, room = r.n + n;  // as many again, for a linear total
      v.resize(room + n);
      memmove(v.begin() + room, v.begin() + cur, n * sizeof(Held));
      cur = room;
    }
    u32 at = cur, to = cur -= r.n;
    for (u32 i = 0; i < r.n; i++) {
      u32 k = gallopIdx(at, v.n, [&](u32 m) { return v[m].s < r[i].s; });
      if (k != at)
        memmove(v.begin() + to, v.begin() + at, (k - at) * sizeof(Held));
      to += k - at;
      v[to++] = Held{r[i].s, r[i].e, y};
      at = k;
    }
  }
  // the ranges of a value in it, but for those in past
  void remove(const Ranges& r) {
    u32 end = v.n, gone = 0;
    for (u32 i = r.n; i-- > 0; gone++) {
      u32 k = lowerBoundIdx(cur, end, [&](u32 m) { return v[m].s < r[i].s; });
      if (k == end || v[k].s != r[i].s)
        break;
      memmove(v.begin() + k + 1 + gone, v.begin() + k + 1, (end - k - 1) * sizeof(Held));
      end = k;
    }
    memmove(v.begin() + cur + gone, v.begin() + cur, (end - cur) * sizeof(Held));
    cur += gone;
  }
  // after the scan: all ranges of the values that stayed
  template <class F>
  void rewind(F&& stays) {
    for (; cur < v.n; cur++)
      past.push(v[cur]);
    v.clear();
    for (const Held& h : past)
      if (stays(h.y))
        v.push(h);
    past.clear();
    cur = 0;
  }
};

}  // namespace

// loopDepth is defined in codegen/cfg.cc

namespace {

// a temporary of one instruction, which must get a register; one that later
// instructions read again, which may lose it and is then rewritten into the former
enum : u8 { TEMP_ONE = 1,
            TEMP_REUSED = 2 };

// state of the iterated spill everywhere rewriting
struct Split {
  Vec<i32> home;    // by vreg: its stack slot once rewritten into temporaries
  Vec<u8> temp;     // by vreg: a temporary of spill code (TEMP_ONE, TEMP_REUSED)
  Vec<u8> isHome;   // by slot: a home slot, accessed by placeholder spill code
  Vec<i32> within;  // by vreg: the header of the loop a loop temporary holds it in, -1 none
  Vec<u8> outer;    // by vreg: lives outside a region of shrinkWrapSplit, its clone within

  u32 rounds = 0;
  u8 noTemps[RC_COUNT] = {};
};

struct RegallocScratch {
  Vec<u32> uses, us, ds;
  Vec<u8> over;
  Split sp;
};
static thread_local RegallocScratch rsc;

// a spill load or store of vreg (or register) v of class c and slot s,
// built on a placeholder register of the class; the final rewrite builds it again
RIVR_NOINLINE void buildAccess(MInst& m, MFunc& f, Target& T, bool load, u32 v, u32 s, const MInst& at, u8 c) {
  u32 ph = !isVreg(v) ? v : f.order[c].n ? f.order[c][0]
                                         : T.ri.order[c][0];
  m = load ? T.spillLoad(ph, s, c) : T.spillStore(ph, s, c);
  for (u32 j = 0; j < (u32)m.nd + m.nu; j++)
    if (m.r[j] == ph)
      m.r[j] = v;
  m.line = at.line;
  m.file = at.file;
  m.site = at.site;
}

RIVR_NOINLINE MInst access(MFunc& f, Target& T, bool load, u32 v, u32 s, const MInst& at, u8 c) {
  MInst m;
  buildAccess(m, f, T, load, v, s, at, c);
  return m;
}

RIVR_NOINLINE void emitAccess(Vec<MInst>& out, MFunc& f, Target& T, bool load, u32 v, u32 s, const MInst& at, u8 c) {
  buildAccess(out.add(), f, T, load, v, s, at, c);
}

// one spilled use of m read from its slot by a memory operand form of the
// instruction (Appel and George 2001: spilling for CISC machines)
template <class Slot, class InArg>
void foldUse(const MFunc& f, Target& T, MInst& m, Slot slot, InArg inArg) {
  for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++) {
    u32 r = m.r[j], n = 0;
    // x = x op x in its slot would leave the temporary of the other use stale
    for (u32 q = m.nd; q < (u32)m.nd + m.nu; q++)
      n += m.r[q] == r;
    i32 s = n > 1 && m.nd && m.r[0] == r ? -1 : slot(r);
    if (s >= 0 && T.foldSpill(f, m, j, (u32)s))
      return;
    i64 off = inArg(r);
    if (off >= 0 && (!m.nd || m.r[0] != r) && T.foldSpill(f, m, j, 0)) {
      m.flags = (m.flags & ~(u32)MF_FRAME) | MF_INARG;
      m.sym = 0;
      m.imm += off;
      return;
    }
  }
}

// a value stored around a loop that does not name it
struct AroundLoop {
  static constexpr bool relocatable = true;
  u32 y = 0, l = 0;
  Vec<LoopExit> exits;
};

struct LoopTempSpec {
  static constexpr bool relocatable = true;
  u32 l = 0;
  bool rw = false, loadInPre = true;
  Vec<LoopExit> exits;
};

// Exit placement points for vreg x leaving loop l; false if any live-out exit is a critical edge.
RIVR_NOINLINE bool findLoopExits(const LoopNest& L, const LiveSets& lv, u32 l, u32 x, Vec<LoopExit>& exits) {
  exits.clear();
  for (const ExitEdge& e : L.exits[l])
    if (lv.liveIn(e.to, x)) {
      if (e.critical)
        return false;
      exits.push(e.at);
    }
  return true;
}

RIVR_NOINLINE MInst firstRealRef(const MFunc& f, const MBlock& mb) {
  for (const MInst& m : mb.insts)
    if (!(m.flags & MF_DBG))
      return m;
  MInst ref;
  ref.line = f.line;
  ref.file = f.file;
  return ref;
}

static RIVR_NOINLINE u32 cloneVreg(MFunc& f, u32 x) {
  u32 t = f.newVreg(f.vclass[x]);
  if (x < f.vsub.n && f.vsub[x])
    f.restrict(t, f.vsub[x]);
  return t;
}

static RIVR_NOINLINE u32 allocSpillSlot(MFunc& f, Target& T, u8 c) {
  f.slots.push(MSlot{T.spillSize(c), T.spillAlign(c), 0});
  f.slots.back().scalable = !T.spillSize(c);  // sized at run time
  return f.slots.n - 1;
}

static RIVR_NOINLINE void insertAtExit(MFunc& f, Target& T, const LoopExit& ex, bool load, u32 v, u32 s, u8 c) {
  MBlock& eb = f.blocks[ex.b];
  if (ex.atStart)
    eb.insts.insert(0, access(f, T, load, v, s, firstRealRef(f, eb), c));
  else {
    u32 jt = (u32)jumpAt(f, T, ex.b, ex.target);
    eb.insts.insert(jt, access(f, T, load, v, s, eb.insts[jt], c));
  }
}

// each use of a vreg in out reads a new temporary loaded (or rematerialized)
// before it, each def writes one stored to the vreg's home slot after it
// at: by vreg the loops whose accesses take a loop temporary
// around: values stored around loops, their registers free there
// a result that live has no use of is not stored: its instruction may be there
// for the flags, which a store changes on some targets
void spillEverywhere(MFunc& f, Target& T, Split& sp, const Vec<u8>& out, const Vec<u8>& remat,
                     const Vec<i32>& rdefIdx, const Vec<MInst>& rematDefs,
                     const Vec<i32>& slot, const LoopNest& L, const Vec<Vec<LoopTempSpec>>& at,
                     const Vec<AroundLoop>& around, const Vec<Ranges>& live, const Vec<u32>& first) {
  const RegInfo& ri = T.ri;
  u32 nv = f.nvregs - VREG0;
  for (u32 x = 0; x < nv; x++)
    if (out[x] && !remat[x])
      sp.home[x] = slot[x];
  while (sp.isHome.n < f.slots.n)
    sp.isHome.push((u8)0);
  for (u32 x = 0; x < nv; x++)
    if (out[x] && !remat[x])
      sp.isHome[(u32)sp.home[x]] = 1;
  auto in = [&](u32 r) { return isVreg(r) && r - VREG0 < nv && out[r - VREG0]; };
  auto load = [&](u32 v, u32 r, const MInst& at) {
    u32 x = r - VREG0;
    if (!remat[x])
      return access(f, T, true, v, (u32)sp.home[x], at, f.vclass[x]);
    MInst m = rematDefs[(u32)rdefIdx[x]];
    m.r[0] = v;
    m.line = at.line;
    m.file = at.file;
    m.site = at.site;
    return m;
  };
  u32 nb = f.blocks.n;
  struct LoopTemp {
    u32 l, t;
    bool rw, loadInPre;
    const Vec<LoopExit>* exits;
  };
  Vec<Vec<LoopTemp>> loopTemp;  // by vreg: loop temporaries
  if (at.n) {
    loopTemp.resize(nv);
    for (u32 x = 0; x < nv; x++)
      for (const LoopTempSpec& s : at[x]) {
        u32 t = cloneVreg(f, x);
        loopTemp[x].push(LoopTemp{s.l, t, s.rw, s.loadInPre, &s.exits});
      }
  }
  // the temporary holding vreg r in block b, 0 if none
  auto held = [&](u32 r, u32 b, bool forDef) -> u32 {
    if (!loopTemp.n || !in(r) || !loopTemp[r - VREG0].n)
      return 0;
    for (const LoopTemp& p : loopTemp[r - VREG0])
      if (L.has(p.l, b) && (!forDef || p.rw))
        return p.t;
    return 0;
  };
  // spill code m of r at r's own home slot
  auto atHome = [&](const MInst& m, u32 r) {
    return in(r) && !remat[r - VREG0] && (i32)m.sym == sp.home[r - VREG0];
  };
  static thread_local Vec<Pair<u32, u32>> tm, promoted;
  static thread_local Vec<MInst> post;
  static thread_local Vec<u32> lastT, lastP, lastG, us, ds, npred;
  promoted.clear();
  if (lastT.n < nv) {
    lastT.resize(nv);
    lastP.resize(nv);
    lastG.resize(nv);
  }
  static thread_local u32 gen = 0;
  auto clearLast = [&]() {
    if (++gen == 0) {
      lastG.fill(0);
      gen = 1;
    }
  };
  clearLast();
  npred.assign(nb, 0);
  for (const MBlock& mb : f.blocks)
    for (u32 s : mb.succs)
      npred[s]++;
  static thread_local Vec<MInst> spOut;
  u32 pos = 0;
  for (u32 b = 0; b < nb; b++) {
    MBlock& mb = f.blocks[b];
    // the recent temporaries stay those of a block that only the end of the block before it enters
    bool follows = false;
    if (b && npred[b] == 1 && !mb.isEhPad && sideJump(T, f.blocks[b - 1].insts) == f.blocks[b - 1].insts.n)
      for (u32 s : f.blocks[b - 1].succs)
        follows |= s == b;
    if (!follows) {
      clearLast();
      pos = 0;
    }
    bool hasSpill = false;
    for (const MInst& m : mb.insts) {
      if (m.flags & MF_DBG) {
        if (loopTemp.n) {
          for (u32 p = 0; p < dbgPieces(m); p++)
            if (dbgKind(m, p) == DK_REG && held(m.r[p], b, true)) {
              hasSpill = true;
              break;
            }
          if (hasSpill)
            break;
        }
        continue;
      }
      if (m.op == OP_SAFEPOINT) {
        for (u32 j = 0; j < m.nu; j++)
          if (in(m.r[j])) {
            hasSpill = true;
            break;
          }
        if (hasSpill)
          break;
        continue;
      }
      for (u32 j = 0; j < (u32)m.nd + m.nu; j++)
        if (in(m.r[j])) {
          hasSpill = true;
          break;
        }
      if (hasSpill)
        break;
    }
    if (!hasSpill) {
      if (pos > 0) {
        for (const MInst& m : mb.insts) {
          if (m.flags & MF_DBG)
            continue;
          pos++;
          if (m.op == OP_SAFEPOINT)
            continue;
          if (instOperandsView(T, f, m, us, ds).clobber) {
            clearLast();
            pos = 0;
            break;
          }
        }
      }
      continue;
    }
    spOut.clear();
    spOut.reserve(mb.insts.n);
    Vec<MInst>& o = spOut;
    u32 next = 2 * first[b];  // the position after the instruction
    for (MInst m : mb.insts) {
      u32 cd, cs;
      if (m.flags & MF_DBG) {
        for (u32 p = 0; p < dbgPieces(m); p++)
          if (dbgKind(m, p) == DK_REG)
            if (u32 t = held(m.r[p], b, true))
              m.r[p] = t;
        o.push(m);
        continue;
      }
      next += 2;
      for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++)
        if (u32 t = held(m.r[j], b, false))
          m.r[j] = t;
      for (u32 j = 0; j < m.nd; j++)
        if (u32 t = held(m.r[j], b, true))
          m.r[j] = t;
      if (m.op == OP_SAFEPOINT)
        for (u32 j = m.nu; j-- > 0;)
          if (in(m.r[j]))
            safepointSlot(m, j, (u32)sp.home[m.r[j] - VREG0]);
      if (m.nd == 1 && in(m.r[0]) && remat[m.r[0] - VREG0])
        continue;
      // a loop temporary spilled again: its loads from and stores to its home go
      else if ((m.flags & MF_SPILL) && atHome(m, isSpillLoad(m) ? m.r[0] : (u32)spillStoreReg(m)))
        continue;
      else if (T.isCopy(m, cd, cs) && in(cd) && in(cs) && !remat[cs - VREG0] && sp.home[cd - VREG0] == sp.home[cs - VREG0])
        continue;
      else if (T.isCopy(m, cd, cs) && in(cd) != in(cs) && ri.classOf(f, cd) == ri.classOf(f, cs)) {
        if (in(cd)) {
          lastG[cd - VREG0] = 0;
          emitAccess(o, f, T, false, cs, (u32)sp.home[cd - VREG0], m, f.vregClass(cd));
        } else if (sp.rounds == 1 && !remat[cs - VREG0] && !sp.temp[cs - VREG0] && lastG[cs - VREG0] == gen &&
                   pos - lastP[cs - VREG0] <= 16) {
          u32 t = lastT[cs - VREG0];
          sp.temp[t - VREG0] = 0;
          promoted.push(makePair(t - VREG0, (u32)sp.home[cs - VREG0]));
          for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++)
            if (m.r[j] == cs)
              m.r[j] = t;
          o.push(m);
        } else {
          o.push(load(cd, cs, m));
        }
        pos++;
      } else {
        pos++;
        bool clob = false;
        us.clear();
        ds.clear();
        instOperands(T, f, m, us, ds, clob);
        tm.clear();
        post.clear();
        auto tempOf = [&](u32 r, bool& fresh, bool isDef) {
          for (auto& p : tm)
            if (p.first == r) {
              fresh = false;
              return p.second;
            }
          u32 x = r - VREG0;
          // reuse a recent temporary in the same block across a short gap
          // (no intervening call, not already a spill temporary, not a def)
          if (!isDef && !sp.temp[x] && lastG[x] == gen && pos - lastP[x] <= 8) {
            bool defSame = false;
            for (u32 j = 0; j < m.nd; j++)
              defSame |= m.r[j] == r;
            if (!defSame) {
              lastP[x] = pos;
              u32 lt = lastT[x] - VREG0;
              if (sp.temp[lt] == TEMP_ONE) {
                sp.temp[lt] = TEMP_REUSED;
                if (!remat[x])
                  promoted.push(makePair(lt, (u32)sp.home[x]));
              }
              tm.push(makePair(r, lastT[x]));
              fresh = false;
              return lastT[x];
            }
          }
          u32 t = cloneVreg(f, x);
          while (sp.temp.n <= t - VREG0)
            sp.temp.push((u8)0);
          sp.temp[t - VREG0] = TEMP_ONE;
          tm.push(makePair(r, t));
          fresh = true;
          return t;
        };
        for (u32 j = 0; j < m.nd; j++)
          if (in(m.r[j]))
            lastG[m.r[j] - VREG0] = 0;
        foldUse(
            f, T, m,
            [&](u32 r) {
              if (!in(r) || remat[r - VREG0])
                return -1;
              u32 x = r - VREG0;
              return !sp.temp[x] && lastG[x] == gen && pos - lastP[x] <= 8 ? -1 : sp.home[x];
            },
            [&](u32 r) -> i64 {
              return in(r) && remat[r - VREG0] && (rematDefs[(u32)rdefIdx[r - VREG0]].flags & MF_INARG) ? rematDefs[(u32)rdefIdx[r - VREG0]].imm : -1;
            });
        bool fresh;
        for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++)
          if (in(m.r[j])) {
            u32 r = m.r[j], t = tempOf(r, fresh, false);
            if (fresh) {
              o.push(load(t, r, m));
              if (!sp.temp[r - VREG0]) {
                lastT[r - VREG0] = t;
                lastP[r - VREG0] = pos;
                lastG[r - VREG0] = gen;
              }
            }
            m.r[j] = t;
          }
        for (u32 j = 0; j < m.nd; j++)
          if (in(m.r[j])) {
            u32 r = m.r[j], t = tempOf(r, fresh, true);
            if (next == 2 * first[b + 1] || live[r - VREG0].covers(next))
              emitAccess(post, f, T, false, t, (u32)sp.home[r - VREG0], m, f.vregClass(t));
            if (!sp.temp[r - VREG0]) {
              lastT[r - VREG0] = t;
              lastP[r - VREG0] = pos;
              lastG[r - VREG0] = gen;
            }
            m.r[j] = t;
          }
        o.pushFast(m);
        for (MInst& s : post)
          o.pushFast(s);
        if (clob)
          clearLast();
      }
    }
    mb.insts.resize(o.n);
    if (o.n)
      memcpy(mb.insts.p, o.p, (size_t)o.n * sizeof(MInst));
  }
  trimVec(spOut, 262144);
  while (sp.home.n < f.nvregs - VREG0)
    sp.home.push(-1);
  for (auto& p : promoted)
    sp.home[p.first] = (i32)p.second;
  while (sp.temp.n < f.nvregs - VREG0)
    sp.temp.push((u8)0);
  while (sp.within.n < f.nvregs - VREG0)
    sp.within.push(-1);
  if (lastT.cap > 16384) {
    lastT.reset();
    lastP.reset();
    lastG.reset();
    gen = 0;
  }
  trimVec(npred, 16384);
  trimVec(promoted, 16384);
  trimVec(tm, 4096);
  trimVec(post, 4096);
  if (!loopTemp.n && !around.n)
    return;
  // in preheaders the stores around loops before the loads of the temporaries
  // that take their registers, at exits the temporaries' stores before the reloads
  for (const AroundLoop& a : around) {
    if (sp.home[a.y] < 0) {
      sp.home[a.y] = (i32)allocSpillSlot(f, T, f.vclass[a.y]);
      while (sp.isHome.n < f.slots.n)
        sp.isHome.push((u8)0);
      sp.isHome[(u32)sp.home[a.y]] = 1;
    }
    insertAtExit(f, T, LoopExit{(u32)L.pre[a.l], L.body[a.l][0], false}, false, VREG0 + a.y, (u32)sp.home[a.y], f.vclass[a.y]);
  }
  auto reload = [&](bool atStart) {
    for (const AroundLoop& a : around)
      for (const LoopExit& ex : a.exits)
        if (ex.atStart == atStart)
          insertAtExit(f, T, ex, true, VREG0 + a.y, (u32)sp.home[a.y], f.vclass[a.y]);
  };
  for (u32 x = 0; x < nv; x++)
    for (const LoopTemp& p : loopTemp[x]) {
      u32 h = L.body[p.l][0], P = (u32)L.pre[p.l];
      sp.home[p.t - VREG0] = sp.home[x];
      sp.within[p.t - VREG0] = (i32)h;
      if (p.loadInPre) {
        Vec<MInst>& pi = f.blocks[P].insts;
        u32 jt = (u32)jumpAt(f, T, P, h);
        pi.insert(jt, load(p.t, VREG0 + x, pi[jt]));
      }
    }
  reload(true);
  for (u32 x = 0; x < nv; x++)
    for (const LoopTemp& p : loopTemp[x])
      for (const LoopExit& ex : *p.exits)
        insertAtExit(f, T, ex, false, p.t, (u32)sp.home[x], f.vclass[x]);
  reload(false);
}

struct CopyHint {
  u32 x, p;
  double w;
  bool dead;  // nothing reads what the copy writes
};
// from position s to e physical register r holds a copy of vreg x, which lives on
struct HeldCopy {
  u32 x, r, s, e;
};
struct CallSite {
  u32 idx, pu, pd;
  double freq;
};
struct AllocScratch {
  Vec<u32> first, uses, defs, ndefs, openEnd, opened;
  Vec<double> wLen, peakFreq;
  Vec<double> weight, useFreq, defFreq, useEntry, defEntry, raw, hintW, effWeight;
  // registers saved apart (planFrame): each block's least frequent dominator (the nearest
  // to the entry); by vreg the nearest dominator of its blocks
  Vec<u32> spot;
  Vec<i32> vdom;
  Vec<u32> saveAt[NPHYS];  // by register: where its saves go, none of them below another
  double saveSum[NPHYS];   // their frequencies
  // one save point for all registers: the heads of the frame's regions and their frequencies,
  // frameAt0 of the blocks that need it whatever the registers
  Vec<u32> frameAt, frameAt0;
  double frameSum = 0, frameSum0 = 0;
  Vec<Ranges> live;
  Vec<CopyHint> copies;
  Vec<HeldCopy> heldCopies;
  Vec<u32> lastDef;
  Vec<i32> rdefIdx, assign, spill;
  Vec<i32> spare[RC_COUNT];  // spill slots of values that took a register after all
  Vec<MInst> rematDefs;
  Vec<Pair<u32, u32>> rematLoc;
  Vec<u8> rematKind;
  Vec<u8> pinned, remat, callSplit, zeroBase, intoPad;
  Vec<CallSite> callSites;
  Vec<u32> partners[NPHYS];  // by register of RegInfo::shortEnc: where its copy partners start to live, ascending
  Vec<u32> starts[RC_COUNT], ordS[RC_COUNT];
  Vec<u32> hintAt, hints, fill, order, restricted;
  Vec<u32> liveEnd, mark, second;
  Occupied occ[NPHYS];
  Vec<u32> evicted;
  u32 marks;
  // scratch for coalesceCopies, allocate, rewriteOperands
  Vec<u32> coalOrder, coalRep, coalLate, coalName[2], coalSeen;
  Vec<u8> coalWeb, splitMask;
  Vec<Ranges> coalMore;
  Vec<RegSet> coalPhys;
  Vec<i32> rwEmergency;
  Vec<u32> rwImpUses, rwImpDefs, rwSplitVregs, rwLiveSplits, rwSplitAt, rwSplitOver, rwCallSlot;
  Vec<u32> rwAfterRegs, rwCallDefs, rwOpUses, rwOpDefs;
  Vec<MInst> rwAfter;
  bool dbg;  // the function has debug markers
};

static thread_local AllocScratch asc;
static thread_local Ranges fixedReg[NPHYS], fixedNoCallReg[NPHYS], callRanges, nonSplitCallRanges;
static thread_local RegSet prevAllocSet;

static RIVR_NOINLINE void trimRegallocScratch() {
  const TrimVec rVecs[] = {
      TRIM_VEC(rsc.uses),
      TRIM_VEC(rsc.us),
      TRIM_VEC(rsc.ds),
      TRIM_VEC(rsc.over),
      TRIM_VEC(rsc.sp.home),
      TRIM_VEC(rsc.sp.temp),
      TRIM_VEC(rsc.sp.isHome),
      TRIM_VEC(rsc.sp.outer),
      TRIM_VEC(rsc.sp.within),
  };
  const TrimVec aVecs[] = {
      TRIM_VEC(asc.first),
      TRIM_VEC(asc.uses),
      TRIM_VEC(asc.defs),
      TRIM_VEC(asc.ndefs),
      TRIM_VEC(asc.openEnd),
      TRIM_VEC(asc.opened),
      TRIM_VEC(asc.lastDef),
      TRIM_VEC(asc.heldCopies),
      TRIM_VEC(asc.vdom),
      TRIM_VEC(asc.spot),
      TRIM_VEC(asc.wLen),
      TRIM_VEC(asc.peakFreq),
      TRIM_VEC(asc.weight),
      TRIM_VEC(asc.useFreq),
      TRIM_VEC(asc.defFreq),
      TRIM_VEC(asc.useEntry),
      TRIM_VEC(asc.defEntry),
      TRIM_VEC(asc.raw),
      TRIM_VEC(asc.hintW),
      TRIM_VEC(asc.effWeight),
      TRIM_VEC(asc.copies),
      TRIM_VEC(asc.rdefIdx),
      TRIM_VEC(asc.assign),
      TRIM_VEC(asc.spill),
      TRIM_VEC(asc.frameAt),
      TRIM_VEC(asc.frameAt0),
      TRIM_VEC(asc.rematDefs),
      TRIM_VEC(asc.rematLoc),
      TRIM_VEC(asc.rematKind),
      TRIM_VEC(asc.pinned),
      TRIM_VEC(asc.zeroBase),
      TRIM_VEC(asc.intoPad),
      TRIM_VEC(asc.remat),
      TRIM_VEC(asc.callSplit),
      TRIM_VEC(asc.callSites),
      TRIM_VEC(asc.hintAt),
      TRIM_VEC(asc.hints),
      TRIM_VEC(asc.fill),
      TRIM_VEC(asc.order),
      TRIM_VEC(asc.restricted),
      TRIM_VEC(asc.liveEnd),
      TRIM_VEC(asc.mark),
      TRIM_VEC(asc.second),
      TRIM_VEC(asc.coalOrder),
      TRIM_VEC(asc.coalRep),
      TRIM_VEC(asc.coalLate),
      TRIM_VEC(asc.coalName[0]),
      TRIM_VEC(asc.coalName[1]),
      TRIM_VEC(asc.coalSeen),
      TRIM_VEC(asc.coalWeb),
      TRIM_VEC(asc.splitMask),
      TRIM_VEC(asc.coalPhys),
      TRIM_VEC(asc.evicted),
      TRIM_VEC(asc.rwEmergency),
      TRIM_VEC(asc.rwImpUses),
      TRIM_VEC(asc.rwImpDefs),
      TRIM_VEC(asc.rwSplitVregs),
      TRIM_VEC(asc.rwLiveSplits),
      TRIM_VEC(asc.rwSplitAt),
      TRIM_VEC(asc.rwSplitOver),
      TRIM_VEC(asc.rwCallSlot),
      TRIM_VEC(asc.rwAfterRegs),
      TRIM_VEC(asc.rwCallDefs),
      TRIM_VEC(asc.rwOpUses),
      TRIM_VEC(asc.rwOpDefs),
      TRIM_VEC(asc.rwAfter),
  };
  trimVecs(rVecs, countof(rVecs), 262144);
  trimVecs(aVecs, countof(aVecs), 262144);
  if ((size_t)asc.live.cap * sizeof(Ranges) > 262144)
    asc.live.reset();
  else
    for (u32 i = 0; i < asc.live.n; i++)
      asc.live[i].trim(16384);
  if ((size_t)asc.coalMore.cap * sizeof(Ranges) > 262144)
    asc.coalMore.reset();
  else {
    for (u32 i = 0; i < asc.coalMore.n; i++)
      asc.coalMore[i].trim();
    asc.coalMore.clear();
  }
  for (u32 c = 0; c < RC_COUNT; c++) {
    trimVecRaw(asc.starts[c].raw(), sizeof(u32));
    trimVecRaw(asc.ordS[c].raw(), sizeof(u32));
  }
  for (u32 w = 0; w < countof(prevAllocSet.w); w++)
    for (u64 m = prevAllocSet.w[w]; m; m &= m - 1) {
      u32 r = w * 64 + (u32)__builtin_ctzll(m);
      fixedReg[r].trim();
      fixedNoCallReg[r].trim();
      trimVecRaw(asc.occ[r].v.raw(), sizeof(Occupied::Held));
      trimVecRaw(asc.occ[r].past.raw(), sizeof(Occupied::Held));
    }
  for (Vec<i32>& v : asc.spare)
    trimVecRaw(v.raw(), sizeof(i32));
  for (Vec<u32>& v : asc.partners)
    trimVecRaw(v.raw(), sizeof(u32));
  callRanges.trim();
  nonSplitCallRanges.trim();
}

struct Allocator {
  MFunc& f;
  Target& T;
  const RegInfo& ri;
  Split& sp;
  AllocScratch& sc;
  Ranges (&fixed)[NPHYS];
  Ranges (&fixedNoCall)[NPHYS];
  Ranges& calls;
  Ranges& nonSplitCalls;
  RegSet& prevAlloc;
  RegSet allocCallerSaved, callClobSet, partClob;
  // of the function as walked
  u32 nb = 0, nv = 0, slots0 = 0;
  const DomTree& dom;
  const Freqs& freqs;
  const LiveSets& lv;
  bool walked = false;   // walk's results are the function's
  bool restart = false;  // spillTo: the target reserved registers, allocate again
  bool apart = false;    // callee-saved registers are saved where they are needed
  u8 withScratch[RC_COUNT] = {};
  static constexpr double bias = 25;
  double unsure = 2;  // an estimated frequency counts this much against one of the entry block
  // the nearest dominator of the blocks that need the frame: before the scan, with its values

  Allocator(MFunc& fn, Target& t, Split& s, AllocScratch& scr, Ranges (&fx)[NPHYS], Ranges (&fxNC)[NPHYS],
            Ranges& cl, Ranges& nscl, RegSet& pa)
      : f(fn), T(t), ri(t.ri), sp(s), sc(scr), fixed(fx), fixedNoCall(fxNC), calls(cl), nonSplitCalls(nscl),
        prevAlloc(pa), dom(fn.an.doms), freqs(fn.an.freqs), lv(fn.an.live) {}

  bool overlaps(u32 a, u32 b) const { return ri.overlaps(a, b); }
  bool vecCall(u8 c, u32 r) const { return c == RC_VEC && calls.n && ri.vecClobbered.has(r); }
  const Vec<u32>& ord(u8 c) const {
    return withScratch[c] ? sc.ordS[c] : f.order[c].n ? f.order[c]
                                                      : ri.order[c];
  }
  bool allowed(u32 x, u32 r) const {
    u8 k = x < f.vsub.n ? f.vsub[x] : 0;
    return !k || (k < countof(ri.sub) && ri.sub[k].has(r));
  }
  bool inSub(u32 r) const { return ri.sub[1].has(r); }
  bool spilled(u32 r) const { return isVreg(r) && sc.assign[r - VREG0] < 0; }
  u32 loc(u32 r) const { return isVreg(r) ? (u32)sc.assign[r - VREG0] : r; }
  RIVR_NOINLINE u32 blockOf(u32 p) const {
    return lowerBoundIdx(1, nb, [&](u32 m) { return 2 * sc.first[m] <= p; }) - 1;
  }
  i32 hintReg(u32 p, const RegSet& ordSet) const {
    i32 r = isVreg(p) ? sc.assign[p - VREG0] : (i32)p;
    return r >= 0 && ordSet.has((u32)r) ? r : -1;
  }
  double hintWeight(u32 x, i32 r, const RegSet& ordSet) const {
    double w = 0;
    for (u32 g = sc.hintAt[x]; g < sc.hintAt[x + 1]; g++)
      if (sc.hints[g] != VREG0 + x && hintReg(sc.hints[g], ordSet) == r)
        w += sc.hintW[g];
    return w;
  }
  // whether vreg x meets the fixed uses of r only where r holds its own copy:
  // x can live there
  RIVR_NOINLINE bool ownCopies(u32 x, u32 r) const {
    const Vec<HeldCopy>& hc = sc.heldCopies;
    Ranges own;
    for (u32 k = lowerBoundIdx(0, hc.n, [&](u32 m) { return hc[m].x < x; }); k < hc.n && hc[k].x == x; k++)
      if (hc[k].r == r)
        own.push(Range{hc[k].s, hc[k].e});
    if (!own.n)
      return false;
    own.finish();
    const Ranges &ix = sc.live[x], &fx = fixed[r];
    u32 i = 0, j = 0, q = 0;
    while (i < ix.n && j < fx.n) {
      u32 s = std::max(ix[i].s, fx[j].s), e = std::min(ix[i].e, fx[j].e);
      while (q < own.n && own[q].e < s)
        q++;
      if (s <= e && (q == own.n || own[q].s > s || own[q].e < e))
        return false;
      if (ix[i].e < fx[j].e)
        i++;
      else
        j++;
    }
    return true;
  }
  bool local(const Ranges& r) const { return blockOf(r.start()) == blockOf(r.end()); }
  // the nearest dominator of the blocks x lives in
  RIVR_NOINLINE i32 domOf(u32 x) const {
    i32& d = sc.vdom[x];
    if (d != -2)
      return d;
    d = -1;
    const Ranges& ix = sc.live[x];
    for (u32 k = 0; k < ix.n && d; k++)
      for (u32 b = blockOf(ix[k].s), e = blockOf(ix[k].e); b <= e && d; b++)
        if (dom.has(b))
          d = d < 0 ? (i32)b : (i32)dom.common((u32)d, b);
    return d;
  }
  // the saves of a register in blocks of this frequency together: with the frame beyond APART_PAYS
  double saveCost(double sum) const { return sum <= APART_PAYS * freqs.freq[0] ? sum : freqs.freq[0]; }
  // The saves and restores r runs more with x in it: a callee-saved register is a value
  // spilled around its uses (George and Appel, TOPLAS 1996), around each region of them at
  // the cheapest dominator (the regions of planFrame)
  double openCost(u32 x, u32 r) const {
    if (f.baseline || f.jitCC || !apart || !ri.calleeSaved.has(r))
      return 0;
    i32 d = domOf(x);
    if (d < 0)
      return 0;
    u32 s = sc.spot[(u32)d];
    double sum = freqs.freq[s];
    for (u32 p : sc.saveAt[r]) {
      if (dom.dominates(p, (u32)d))
        return 0;
      if (!dom.dominates(s, p))
        sum += freqs.freq[p];
    }
    double c = 2 * (saveCost(sum) - saveCost(sc.saveSum[r]));
    return c > 0 ? c : 0;
  }
  // The same where one save point holds the frame with all its registers. What its saves run
  // at with x's blocks among those that need it: at the heads of their regions (frameBlocks)
  double frameFreq(u32 x) const {
    i32 d = domOf(x);
    if (d < 0)
      return sc.frameSum;
    u32 s = sc.spot[(u32)d];
    double sum = freqs.freq[s];
    for (u32 p : sc.frameAt) {
      if (dom.dominates(p, (u32)d))
        return sc.frameSum;
      if (!dom.dominates(s, p))
        sum += freqs.freq[p];
    }
    return sum < freqs.freq[0] ? sum : freqs.freq[0];
  }
  // what the target's instructions for one more register run there, and those of the
  // registers saved already more often with x's blocks in the frame
  double frameSave(u32 x, u32 r, const RegSet& used, const u32 (&usedCS)[RC_COUNT]) const {
    if (f.baseline || f.jitCC || !ri.calleeSaved.has(r))
      return 0;
    double at = frameFreq(x), c = 0;
    if (used.has(r) && at <= sc.frameSum)
      return 0;
    for (u32 k = 0; k < RC_COUNT && at > sc.frameSum; k++)
      for (u32 j = 0; j < usedCS[k]; j++)
        c += T.saveInsns((u8)k, j, f.hasCalls) * (at - sc.frameSum);
    return used.has(r) ? c : c + T.saveInsns(ri.cls[r], usedCS[ri.cls[r]], f.hasCalls) * (domOf(x) < 0 ? freqs.freq[0] : at);
  }
  // block d needs the frame: a region of its own, the entry where the regions run more
  void frameAdd(Vec<u32>& at, double& sum, u32 d) const {
    u32 s = sc.spot[d], n = 0;
    double all = freqs.freq[s];
    for (u32 p : at) {
      if (dom.dominates(p, d))
        return;
      if (!dom.dominates(s, p)) {
        at[n++] = p;
        all += freqs.freq[p];
      }
    }
    at.resize(n);
    if (all >= freqs.freq[0]) {
      at.clear();
      s = 0;
      all = freqs.freq[0];
    }
    at.push(s);
    sum = all;
  }
  void needFrame(u32 x) {
    if (!f.baseline && !apart && domOf(x) >= 0)
      frameAdd(sc.frameAt, sc.frameSum, (u32)domOf(x));
  }
  // x lives outside a region of shrinkWrapSplit: there it takes no register
  // that the values within have to save, which the split is for
  bool keptOut(u32 x, u32 r) const { return x < sp.outer.n && sp.outer[x] && openCost(x, r) > 0; }
  void saveFor(u32 x, u32 r) {
    if (f.baseline || f.jitCC)
      return;
    if (!apart) {
      if (ri.calleeSaved.has(r))
        needFrame(x);
      return;
    }
    if (!ri.calleeSaved.has(r) || domOf(x) < 0)
      return;
    u32 d = (u32)domOf(x), s = sc.spot[d], n = 0;
    Vec<u32>& at = sc.saveAt[r];
    double sum = freqs.freq[s];
    for (u32 p : at) {
      if (dom.dominates(p, d))
        return;
      if (!dom.dominates(s, p)) {
        at[n++] = p;
        sum += freqs.freq[p];
      }
    }
    at.resize(n);
    if (sum > APART_PAYS * freqs.freq[0]) {
      at.clear();
      s = 0;
      sum = freqs.freq[0];
    }
    at.push(s);
    sc.saveSum[r] = sum;
  }
  [[gnu::noinline]] void spillTo(u32 x) {
    if (sc.remat[x])
      return;
    // scalable vectors: slots sized at run time, the allocation again once the target reserved their addressing
    if (f.vclass[x] == RC_VEC && !T.vecSpills()) {
      if (!T.scalableSpills())
        fatal("internal: vector register spill not supported yet in '%s'", S(f.name));
      if (!f.scalableSlots) {
        f.scalableSlots = true;
        T.reserveScalable(f);
        restart = true;
      }
    }
    Vec<i32>& spare = sc.spare[f.vclass[x]];
    if (spare.n) {
      sc.spill[x] = spare.back();
      spare.pop();
    } else
      sc.spill[x] = (i32)allocSpillSlot(f, T, f.vclass[x]);
    needFrame(x);
  }
  [[gnu::noinline]] static void emitAt(Vec<MInst>& out, const MInst& x, const MInst& at) {
    out.push(x);
    MInst& n = out.back();
    n.line = at.line;
    n.file = at.file;
    n.site = at.site;
  }
  [[gnu::noinline]] void emitReload(Vec<MInst>& out, u32 reg, u32 r, const MInst& at) const {
    u32 x = r - VREG0;
    MInst& ld = out.add();
    ld = sc.remat[x] ? sc.rematDefs[(u32)sc.rdefIdx[x]] : T.spillLoad(reg, (u32)sc.spill[x], f.vclass[x]);
    if (sc.remat[x])
      ld.r[0] = reg;
    ld.line = at.line;
    ld.file = at.file;
    ld.site = at.site;
  }
  [[gnu::noinline]] void emitStore(Vec<MInst>& out, u32 reg, u32 slot, u8 cls, const MInst& at) const {
    emitAt(out, T.spillStore(reg, slot, cls), at);
  }
  [[gnu::noinline]] void emitLoad(Vec<MInst>& out, u32 reg, u32 slot, u8 cls, const MInst& at) const {
    emitAt(out, T.spillLoad(reg, slot, cls), at);
  }
  [[gnu::noinline]] bool mapDbg(MInst& d, const Vec<u32>* preSplits, const Vec<u32>& callSlot) const {
    bool changed = false;
    for (u32 p = 0; p < dbgPieces(d); p++) {
      if (dbgKind(d, p) != DK_REG || !isVreg(d.r[p]))
        continue;
      u32 x = d.r[p] - VREG0;
      if (preSplits) {
        bool inSplit = false;
        for (u32 sx : *preSplits)
          if (sx == x) {
            inSplit = true;
            break;
          }
        if (inSplit && !sc.remat[x]) {
          setDbgKind(d, p, DK_SPILL);
          d.r[p] = callSlot[x];
          changed = true;
          continue;
        }
      }
      if (sc.assign[x] >= 0)
        d.r[p] = (u32)sc.assign[x];
      else if (sc.spill[x] >= 0 || sp.home[x] >= 0) {
        setDbgKind(d, p, DK_SPILL);
        d.r[p] = (u32)(sc.spill[x] >= 0 ? sc.spill[x] : sp.home[x]);
      } else
        setDbgKind(d, p, DK_NONE);
    }
    return changed;
  }

  [[gnu::noinline]] void walk();
  [[gnu::noinline]] void weigh();
  // the values in r that x meets, each once, until fn is false
  template <class F>
  bool eachHolder(u32 x, u32 r, F&& fn) {
    const Occupied& o = sc.occ[r];
    sc.marks++;
    for (u32 i = 0, j = o.cur; o.next(sc.live[x], i, j); j++) {
      u32 y = o.v[j].y;
      if (sc.mark[y] != sc.marks && !fn(y))
        return false;
      sc.mark[y] = sc.marks;
    }
    return true;
  }
  // the call sites that x lives across, in order
  template <class F>
  void eachCrossed(u32 x, F&& fn) const {
    const Ranges& ix = sc.live[x];
    const Vec<CallSite>& cs = sc.callSites;
    for (u32 i = 0, k = 0; i < ix.n; i++)
      for (k = gallopIdx(k, cs.n, [&](u32 m) { return cs[m].pd < ix[i].s; }); k < cs.n && cs[k].pd <= ix[i].e; k++)
        if (ix[i].s <= cs[k].pu)
          fn(k);
  }
  // the values in r that x meets go to memory
  RIVR_NOINLINE void evict(u32 x, u32 r) {
    Vec<u32>& gone = sc.evicted;
    gone.clear();
    eachHolder(x, r, [&](u32 y) {
      sc.assign[y] = -1;
      sc.callSplit[y] = 0;
      spillTo(y);
      sc.occ[r].hinted[f.vclass[y]] -= sc.hintAt[y] < sc.hintAt[y + 1];
      gone.push(y);
      return true;
    });
    for (u32 y : gone)
      sc.occ[r].remove(sc.live[y]);
  }
  [[gnu::noinline]] i32 pickSpillOrCallSplit(u32 x, u8 c, u32 pos, u32 end, bool avoid,
                                             const RegSet (&inOrd)[RC_COUNT], u32* fixedCur, u32* fixedNoCallCur,
                                             u32& callsCur, double* cost, double* mem, double save);
  [[gnu::noinline]] void linearScan();
  [[gnu::noinline]] void rewriteLoopSpills(Vec<u8>& split);
  [[gnu::noinline]] void computeSplitDbg(Vec<i32>& varMap, Vec<MInst>& dbgPool, Vec<u32>& dbgHash, Vec<Vec<i32>>& dbgIn, u32& nsv);
  [[gnu::noinline]] void endDeadDbg();
  [[gnu::noinline]] void rewriteOperands();
};

// The live ranges, copies, calls and the frequencies of each vreg's reads and
// writes, by a backward walk of each block
void Allocator::walk() {
  walked = true;
  nb = f.blocks.n;
  nv = f.nvregs - VREG0;
  Vec<u32>& first = sc.first;
  first.resize(nb + 1);
  // positions count instructions, not debug markers: -g must not change
  // the intervals (nor the allocation)
  u32 ni = 0;
  bool hasInArgStore = false;
  if (!f.hasDbg) {
    for (u32 b = 0; b < nb; b++) {
      first[b] = ni;
      ni += f.blocks[b].insts.n;
    }
    first[nb] = ni;
    sc.dbg = false;
  } else {
    for (u32 b = 0; b < nb; b++) {
      first[b] = ni;
      for (const MInst& m : f.blocks[b].insts)
        ni += !(m.flags & MF_DBG);
    }
    first[nb] = ni;
    sc.dbg = false;
    for (u32 b = 0; b < nb && !sc.dbg; b++)
      sc.dbg = first[b + 1] - first[b] != f.blocks[b].insts.n;
  }

  vregLiveness(f, T);
  Vec<u32>& uses = sc.uses;
  Vec<u32>& defs = sc.defs;
  const Vec<double>* bfreq = f.baseline ? nullptr : &blockFreqs(f).freq;
  apart = !f.baseline && !f.jitCC && T.saveApart && edgeFrames(f, T);
  unsure = f.counted ? 1 : 2;
  sc.frameAt0.clear();
  sc.frameSum0 = 0;
  if (!f.baseline) {
    blockDominators(f);
    sc.spot.assign(nb, 0);
    for (u32 b : dom.rpo) {
      u32 d = sc.spot[(u32)dom.idom[b]];
      sc.spot[b] = (*bfreq)[b] < (*bfreq)[d] ? b : d;
    }
    if (f.hasAlloca)
      frameAdd(sc.frameAt0, sc.frameSum0, 0);
  }
  // live ranges by a backward walk of each block; spill weights; copy hints
  Vec<Ranges>& live = sc.live;
  if (nv > live.n)
    live.resize(nv);
  for (u32 x = 0; x < nv; x++)
    live[x].clear();
  Vec<double>& weight = sc.weight;
  Vec<double>& useFreq = sc.useFreq;
  Vec<double>& defFreq = sc.defFreq;
  Vec<double>&wLen = sc.wLen, &peakFreq = sc.peakFreq;
  const bool baseMode = f.baseline;
  weight.assign(nv, 0);
  useFreq.assign(nv, 0);
  defFreq.assign(nv, 0);
  if (!baseMode) {
    sc.useEntry.assign(nv, 0);
    sc.defEntry.assign(nv, 0);
    sc.intoPad.assign(nv, 0);
    for (u32 b = 0; b < nb; b++)
      for (u32 k = lv.inOff[b]; f.blocks[b].isEhPad && k < lv.inOff[b + 1]; k++)
        sc.intoPad[lv.in[k]] = 1;
  }
  wLen.assign(nv, 0);
  peakFreq.assign(nv, 0);
  Vec<CopyHint>& copies = sc.copies;  // vreg, partner (vreg or physical), block frequency
  copies.clear();
  Vec<HeldCopy>& heldCopies = sc.heldCopies;
  heldCopies.clear();
  Vec<u32>& lastDef = sc.lastDef;  // by vreg: its next definition in the block walked, if after the position
  lastDef.assign(nv, 0);
  Vec<u32>& ndefs = sc.ndefs;
  Vec<i32>& rdefIdx = sc.rdefIdx;
  Vec<Pair<u32, u32>>& rematLoc = sc.rematLoc;  // (block, inst) of constant loads defining rematerializable vregs
  Vec<u8>& rematKind = sc.rematKind;            // 1: cheap, 2: rematCost > 1, 3: MF_INARG
  Vec<u8>& pinned = sc.pinned;
  ndefs.assign(nv, 0);
  rdefIdx.assign(nv, -1);
  rematLoc.clear();
  rematKind.clear();
  pinned.assign(nv, 0);
  sc.zeroBase.assign(nv, 0);
  Vec<CallSite>& callSites = sc.callSites;
  callSites.clear();
  RegSet allocSet = ri.allocatable;
  for (u32 c = 0; c < RC_COUNT; c++)
    for (u32 k = 0; k < countof(ri.scratch[c]); k++)
      if (ri.scratchFree[c] >> k & 1 && ri.scratch[c][0] != ri.scratch[c][1])
        allocSet.set(ri.scratch[c][k]);
  for (u32 w = 0; w < countof(allocSet.w); w++)
    for (u64 m = allocSet.w[w] | prevAlloc.w[w]; m; m &= m - 1) {
      u32 r = w * 64 + (u32)__builtin_ctzll(m);
      fixed[r].clear();
      if (!baseMode)
        fixedNoCall[r].clear();
    }
  prevAlloc = allocSet;
  calls.clear();
  if (!baseMode)
    nonSplitCalls.clear();
  allocCallerSaved = {};
  callClobSet = {};
  partClob = {};
  RegSet somePreserved = f.callPreserved;
  if (f.callKnown)
    for (const MBlock& mb : f.blocks)
      for (const MInst& m : mb.insts)
        if (m.op == ri.directCall && m.sym < f.callKnown->n)
          for (u32 w = 0; w < countof(somePreserved.w); w++)
            somePreserved.w[w] |= (*f.callKnown)[m.sym].w[w];
  for (u32 w = 0; w < countof(allocSet.w); w++) {
    allocCallerSaved.w[w] = allocSet.w[w] & ri.callerSaved.w[w] & ~somePreserved.w[w];
    partClob.w[w] = allocSet.w[w] & ri.callerSaved.w[w] & somePreserved.w[w] & ~f.callPreserved.w[w];
  }
  for (u32 r = 0; r < NPHYS; r++)
    if (ri.hasAny(allocCallerSaved, r))
      callClobSet.set(r);
  Vec<u32>& openEnd = sc.openEnd;
  Vec<u32>& opened = sc.opened;
  openEnd.assign(nv, NONE);
  static thread_local Vec<u8> coldDeopt, hotUse;
  bool hasDeopt = false;
  if (!baseMode) {
    for (u32 b = 0; b < nb; b++)
      if (f.blocks[b].isDeopt) {
        hasDeopt = true;
        break;
      }
    if (hasDeopt) {
      coldDeopt.assign(nb, 0);
      for (u32 b = 0; b < nb; b++)
        coldDeopt[b] = f.blocks[b].isDeopt ? 1 : 0;
      for (u32 pass = 0; pass < 3; pass++) {
        bool ch = false;
        for (u32 b = nb; b-- > 1;) {
          if (coldDeopt[b] || !f.blocks[b].succs.n)
            continue;
          bool allCold = true;
          for (u32 s : f.blocks[b].succs)
            if (!coldDeopt[s]) {
              allCold = false;
              break;
            }
          if (allCold) {
            coldDeopt[b] = 1;
            ch = true;
          }
        }
        if (!ch)
          break;
      }
      hotUse.assign(nv, 0);
    }
  }
  u32 fixEnd[NPHYS];
  const bool hasEarly = T.hasEarlyDef, hasBDef = T.hasBranchDef, hasWRA = T.hasWritesRA;
  for (u32 b = 0; b < nb; b++) {
    u32 bs = 2 * first[b], be = first[b + 1] > first[b] ? 2 * first[b + 1] - 1 : bs;
    double freq = bfreq ? (*bfreq)[b] : 1.0;
    opened.clear();
    for (u32 k = lv.outOff[b]; k < lv.outOff[b + 1]; k++) {
      u32 x = lv.out[k];
      openEnd[x] = be;
      opened.pushFast(x);
    }
    RegSet fixOpen;
    MBlock& mb = f.blocks[b];
    u32 real = first[b + 1] - first[b];
    u32 csStart = callSites.n;
    for (u32 k = mb.insts.n; k-- > 0;) {
      MInst& m = mb.insts[k];
      u16 fl = m.flags;
      if (fl & MF_DBG)
        continue;
      if ((fl & MF_INARG) && !m.nd)
        hasInArgStore = true;
      u32 idx = first[b] + --real, pu = 2 * idx, pd = pu + 1;
      if (m.index && m.shift && !m.imm && !(fl & MF_DATA) && isVreg(m.r[m.base]))
        sc.zeroBase[m.r[m.base] - VREG0] = 1;
      InstOpsView ov = instOperandsView(T, f, m, uses, defs);
      bool splitCall = !baseMode && ov.clobber && !m.pred && !m.nd;
      // as frameNeed's
      if (!baseMode && !apart && dom.has(b) && (ov.clobber || mb.isEhPad || (fl & (MF_FRAME | MF_INARG)) || (hasWRA && T.writesRA(m))))
        frameAdd(sc.frameAt0, sc.frameSum0, b);
      if (splitCall)
        callSites.pushFast(CallSite{idx, pu, pd, freq});
      u32 pv = (hasEarly && T.earlyDef(m)) ? pu : pd;
      u32 cd, cs;
      bool mayCopy = m.nd == 1 && (m.nu == 1 || (m.nu == 2 && m.r[1] == m.r[2]));
      if (mayCopy && T.isCopy(m, cd, cs) && cd != cs) {
        bool dead = isVreg(cd) && openEnd[cd - VREG0] == NONE;
        if (isVreg(cd))
          copies.pushFast(CopyHint{cd - VREG0, cs, freq, dead});
        if (isVreg(cs))
          copies.pushFast(CopyHint{cs - VREG0, cd, freq, dead});
      }
      RegSet kept = ov.clobber ? (f.callKnown ? callPreservedOf(f, m, ri.directCall) : f.callPreserved) : RegSet{};
      for (u32 j = 0; j < ov.dn; j++) {
        u32 d = ov.dp[j];
        if (isVreg(d)) {
          u32 x = d - VREG0;
          defFreq[x] += freq;
          if (!baseMode && !b)
            sc.defEntry[x] += freq;
          lastDef[x] = pv;
          if (hasBDef)
            pinned[x] |= T.branchDef(m);
          if (!ndefs[x]++ && !(fl & MF_HERE) && m.nd == 1 && m.r[0] == d && T.remat(m)) {
            rdefIdx[x] = (i32)rematLoc.n;
            rematLoc.pushFast(makePair(b, k));
            rematKind.pushFast((fl & MF_INARG) ? (u8)3 : T.rematCost(m) > 1 ? (u8)2
                                                                            : (u8)1);
          }
          if (openEnd[x] != NONE) {
            live[x].push(Range{pv, openEnd[x]});
            wLen[x] += freq * (double)(openEnd[x] - pv + 1);
            if (freq > peakFreq[x])
              peakFreq[x] = freq;
            openEnd[x] = NONE;
          } else {
            live[x].push(Range{pv, pd});
            wLen[x] += freq * (double)(pd - pv + 1);
            if (freq > peakFreq[x])
              peakFreq[x] = freq;
          }
        } else if (allocSet.has(d)) {
          bool open = fixOpen.has(d);
          // A call lists every possible return register. Keep actual result uses fixed.
          if (ov.clobber && !open && kept.has(d))
            continue;
          u32 fe = open ? fixEnd[d] : pd;
          if (open && ov.dn == 1 && !m.pred && mayCopy && T.isCopy(m, cd, cs) && cd == d && isVreg(cs) && openEnd[cs - VREG0] != NONE &&
              (lastDef[cs - VREG0] <= pv || lastDef[cs - VREG0] > fe))
            heldCopies.pushFast(HeldCopy{cs - VREG0, d, pv, fe});
          fixed[d].push(Range{pv, fe});
          if (!baseMode && (!splitCall || open))
            fixedNoCall[d].push(Range{pv, fe});
          if (open)
            fixOpen.clr(d);
        }
      }
      if (ov.clobber) {
        calls.push(Range{pd, pd});
        if (!baseMode && !splitCall) {
          nonSplitCalls.push(Range{pd, pd});
          for (u32 w = 0; w < countof(allocCallerSaved.w); w++)
            for (u64 bits = allocCallerSaved.w[w]; bits; bits &= bits - 1)
              fixedNoCall[w * 64 + (u32)__builtin_ctzll(bits)].push(Range{pd, pd});
        }
        for (u32 w = 0; w < countof(partClob.w); w++)
          for (u64 bits = partClob.w[w] & ~kept.w[w]; bits; bits &= bits - 1) {
            u32 r = w * 64 + (u32)__builtin_ctzll(bits);
            fixed[r].push(Range{pd, pd});
            if (!baseMode && !splitCall)
              fixedNoCall[r].push(Range{pd, pd});
          }
      }
      for (u32 j = 0; j < ov.un; j++) {
        u32 u = ov.up[j];
        if (isVreg(u)) {
          u32 x = u - VREG0;
          useFreq[x] += freq;
          if (hasDeopt && !coldDeopt[b])
            hotUse[x] = 1;
          if (!baseMode && !b)
            sc.useEntry[x] += freq;
          if (freq > peakFreq[x])
            peakFreq[x] = freq;
          if (openEnd[x] == NONE) {
            openEnd[x] = pu;
            opened.pushFast(x);
          }
        } else if (allocSet.has(u) && !fixOpen.has(u)) {
          fixEnd[u] = pu;
          fixOpen.set(u);
        }
      }
    }
    if (!baseMode)
      for (u32 i = csStart, j = callSites.n; i + 1 < j; i++, j--) {
        CallSite tmp = callSites[i];
        callSites[i] = callSites[j - 1];
        callSites[j - 1] = tmp;
      }
    for (u32 x : opened)
      if (openEnd[x] != NONE) {
        live[x].push(Range{bs, openEnd[x]});
        wLen[x] += freq * (double)(openEnd[x] - bs + 1);
        openEnd[x] = NONE;
      }
    // physical registers are never live across blocks
    for (u32 w = 0; w < countof(fixOpen.w); w++)
      for (u64 m = fixOpen.w[w]; m; m &= m - 1) {
        u32 r = w * 64 + (u32)__builtin_ctzll(m);
        fixed[r].push(Range{bs, fixEnd[r]});
        if (!baseMode)
          fixedNoCall[r].push(Range{bs, fixEnd[r]});
      }
  }
  for (u32 x = 0; x < nv; x++)
    if (live[x].n > 1)
      live[x].finish();
  for (u32 w = 0; w < countof(allocSet.w); w++)
    for (u64 m = allocSet.w[w]; m; m &= m - 1) {
      u32 r = w * 64 + (u32)__builtin_ctzll(m);
      if (fixed[r].n > 1)
        fixed[r].finish();
      if (!baseMode && fixedNoCall[r].n > 1)
        fixedNoCall[r].finish();
    }
  if (calls.n > 1)
    calls.finish();
  if (!baseMode && nonSplitCalls.n > 1)
    nonSplitCalls.finish();
  // a safepoint's table names registers and slots only
  if (f.hasSafepoints)
    for (const MBlock& mb : f.blocks)
      for (const MInst& m : mb.insts)
        for (u32 j = 0; m.op == OP_SAFEPOINT && j < m.nu; j++)
          if (isVreg(m.r[j]))
            rdefIdx[m.r[j] - VREG0] = -1;
  Vec<u8>& remat = sc.remat;
  remat.resize(nv);
  for (u32 x = 0; x < nv; x++) {
    double w = useFreq[x] + defFreq[x];
    remat[x] = rdefIdx[x] >= 0 && ndefs[x] == 1 && (!hasInArgStore || rematKind[(u32)rdefIdx[x]] != 3);
    if (remat[x]) {
      u8 rk = rematKind[(u32)rdefIdx[x]];
      w *= rk == 3 ? 0.85 : rk == 2 ? 0.65
                                    : 0.25;
    } else if (hasDeopt && !hotUse[x] && useFreq[x] > 0) {
      w *= 0.05;
    }
    weight[x] = w;
  }
  if (hasDeopt) {
    if (coldDeopt.cap > 16384)
      coldDeopt.reset();
    if (hotUse.cap > 16384)
      hotUse.reset();
  }
}

// The spill weights and the copy partners, of what walk found
void Allocator::weigh() {
  Vec<Ranges>& live = sc.live;
  Vec<double>&weight = sc.weight, &wLen = sc.wLen, &peakFreq = sc.peakFreq;
  Vec<u8>& pinned = sc.pinned;
  Vec<CopyHint>& copies = sc.copies;
  Vec<HeldCopy>& heldCopies = sc.heldCopies;
  // weights per instruction covered, plus 25 so short intervals count by
  // their uses (as Chaitin's cost / degree)
  Vec<double>& raw = sc.raw;
  raw.resize(nv);
  for (u32 x = 0; x < nv; x++)
    raw[x] = weight[x];
  u32 maxEnd[RC_COUNT] = {};
  bool hasCls[RC_COUNT] = {};
  for (u32 x = 0; x < nv; x++)
    if (live[x].n) {
      u32 c = f.vclass[x];
      hasCls[c] = true;
      u32 e = live[x].end();
      if (e > maxEnd[c])
        maxEnd[c] = e;
    }
  Vec<u32>* starts = sc.starts;
  for (u32 c = 0; c < RC_COUNT; c++) {
    if (!hasCls[c])
      continue;
    starts[c].resize(maxEnd[c] + 1);
    memset(starts[c].p, 0, (size_t)(maxEnd[c] + 1) * sizeof(u32));
  }
  for (u32 x = 0; x < nv; x++)
    if (live[x].n)
      starts[f.vclass[x]].p[live[x].start()]++;
  for (u32 c = 0; c < RC_COUNT; c++) {
    if (!hasCls[c])
      continue;
    u32* p = starts[c].p;
    u32 n = maxEnd[c] + 1;
    for (u32 i = 1; i < n; i++)
      p[i] += p[i - 1];
  }
  for (u32 x = 0; x < nv; x++) {
    const Ranges& ix = live[x];
    if (!ix.n)
      continue;
    if (sp.temp[x] == TEMP_ONE || pinned[x]) {
      weight[x] = HUGE_VAL;
      continue;
    }
    double effSize = peakFreq[x] > 0 ? wLen[x] / peakFreq[x] : 0.0;
    if (effSize <= 0.0) {
      u32 size = 0;
      const Range* rp = ix.data();
      for (u32 k = 0; k < ix.n; k++)
        size += rp[k].e - rp[k].s + 1;
      effSize = (double)size;
    }
    weight[x] /= effSize / 2.0 + bias;
    // no interval of the class starts inside: spilling it frees a register
    // for nobody (Chaitin 1982: infinite cost), evict others instead
    const u32* p = starts[f.vclass[x]].p;
    if (p[ix.end()] == p[ix.start()])
      weight[x] = HUGE_VAL;
  }
  msort(heldCopies, [](const HeldCopy& a, const HeldCopy& b) { return a.x < b.x; });

  // copy partners by vreg (CSR) with their block frequencies
  Vec<u32>& hintAt = sc.hintAt;
  Vec<u32>& hints = sc.hints;
  Vec<double>& hintW = sc.hintW;
  hintAt.assign(nv + 1, 0);
  for (auto& c : copies)
    hintAt[c.x + 1]++;
  for (u32 x = 0; x < nv; x++)
    hintAt[x + 1] += hintAt[x];
  hints.resize(copies.n);
  hintW.resize(copies.n);
  Vec<u32>& fill = sc.fill;
  fill.resize(nv);
  for (u32 x = 0; x < nv; x++)
    fill[x] = hintAt[x];
  for (auto& c : copies) {
    u32 at = fill[c.x]++;
    hints[at] = c.p;
    hintW[at] = c.w;
  }
}

i32 Allocator::pickSpillOrCallSplit(u32 x, u8 c, u32 pos, u32 end, bool avoid, const RegSet (&inOrd)[RC_COUNT],
                                    u32* fixedCur, u32* fixedNoCallCur, u32& callsCur, double* cost, double* mem, double save) {
  Vec<u8>& callSplit = sc.callSplit;
  Vec<double>& weight = sc.weight;
  Vec<double>& effWeight = sc.effWeight;
  Vec<u32>& hintAt = sc.hintAt;
  Vec<u32>& hints = sc.hints;
  Vec<CallSite>& callSites = sc.callSites;
  const Ranges& ix = sc.live[x];

  // the loads and stores of y in memory
  auto inMem = [&](u32 y) {
    if (f.baseline)
      return sc.remat[y] ? sc.useFreq[y] : sc.useFreq[y] + sc.defFreq[y];
    double e = sc.remat[y] ? sc.useEntry[y] : sc.useEntry[y] + sc.defEntry[y];
    return unsure * (sc.remat[y] ? sc.useFreq[y] : sc.useFreq[y] + sc.defFreq[y]) - (unsure - 1) * e;
  };
  // Charge each register for all overlapping intervals it would evict.
  for (u32 r : ord(c)) {
    cost[r] = mem[r] = 0;
    bool can = allowed(x, r) && eachHolder(x, r, [&](u32 y) {
                 cost[r] += effWeight[y];
                 mem[r] += inMem(y);
                 return f.vclass[y] == c;
               });
    for (u32 a : ri.alias[r])
      can = can && !sc.occ[a].meets(ix);
    if (!can)
      cost[r] = -1;
  }

  auto conflict = [&](u32 r, Ranges* ranges, u32* cur) {
    if (ranges[r].n && ix.intersectFrom(ranges[r], cur[r]) != NONE)
      return true;
    for (u32 a : ri.alias[r])
      if (ranges[a].n && ix.intersectFrom(ranges[a], cur[a]) != NONE)
        return true;
    return false;
  };
  bool callHit = calls.n && ix.intersectFrom(calls, callsCur) != NONE;
  i32 pick = -1;
  double budget = weight[x];
  // a value that takes a register in any case puts out the holders that cost least in memory
  bool byMem = weight[x] == HUGE_VAL;
  for (u32 r : ord(c))
    if (save == 0 && cost[r] >= 0 && cost[r] < weight[x] && !conflict(r, fixed, fixedCur) &&
        !(callHit && (callClobSet.has(r) || vecCall(c, r))) && (byMem ? pick < 0 || mem[r] < mem[pick] : cost[r] < budget)) {
      pick = (i32)r;
      budget = cost[r];
    }

  // Opening a callee-saved register (save) competes with x in memory, with a register whose
  // values go to memory for it, and with a split around the calls x crosses (Lueh and Gross,
  // "Call-cost directed register allocation", PLDI 1997), by their loads and stores
  double alt = save;
  i32 ev = -1;
  bool xMem = false;
  // (in the first scan: the later ones place the spill code of its choices)
  if (save > 0 && !sp.rounds) {
    if (weight[x] != HUGE_VAL && inMem(x) < alt) {
      alt = inMem(x);
      xMem = true;
    }
    for (u32 r : ord(c))
      if (cost[r] > 0 && cost[r] != HUGE_VAL && mem[r] < alt && !conflict(r, fixed, fixedCur) &&
          !(callHit && (callClobSet.has(r) || vecCall(c, r))) && openCost(x, r) <= 0) {
        ev = (i32)r;
        alt = mem[r];
        xMem = false;
      }
  }
  // A split around calls competes with both spilling x and evicting
  // the cheapest occupants of a register preserved across the calls. A call
  // that throws does not return to the reload after it: not into a landing pad.
  if (budget > 0 && (pick < 0 || weight[x] != HUGE_VAL || byMem)) {
    if (f.level > 0 && !f.baseline && !sp.temp[x] && callSites.n && !sc.intoPad[x] && callHit &&
        (sc.remat[x] || c != RC_VEC || T.vecSpills())) {
      double callFreq = 0;
      u32 nCrossed = 0;
      eachCrossed(x, [&](u32 k) {
        callFreq += callSites[k].freq;
        nCrossed++;
      });
      double spillCost = sc.remat[x] ? sc.useFreq[x] : sc.useFreq[x] + sc.defFreq[x];
      double callCost = sc.remat[x] ? sc.defFreq[x] + callFreq : 2.0 * callFreq;
      if (nCrossed && callCost < spillCost && (save == 0 || (callCost < alt && (nCrossed == 1 || callFreq < 0.1 * freqs.freq[0])))) {
        double saveCost = weight[x] == HUGE_VAL ? 0 : weight[x] * (callCost / spillCost);
        i32 csPick = -1, csBest = -1;
        double limit = byMem ? weight[x] : budget - saveCost;
        // For a free register compare the geometric means of total and
        // normalized costs, so a long interval alone cannot dominate.
        bool preferFree = save > 0;
        if (save > 0)
          limit = 0;
        if (pick >= 0 && limit <= 0) {
          const Occupied& o = sc.occ[pick];
          if (o.cur < o.v.n && o.v[o.cur].s <= pos) {
            u32 y = o.v[o.cur].y;
            preferFree |= !callSplit[y] && weight[y] * sc.raw[y] > saveCost * callCost;
          }
        }
        RegSet freeNoCall;
        bool nonSplitHit = c == RC_VEC && nonSplitCalls.n && ix.intersect(nonSplitCalls) != NONE;
        for (u32 r : ord(c)) {
          if (cost[r] < 0 || (save > 0 && !callClobSet.has(r) && !partClob.has(r) && !vecCall(c, r)) || (cost[r] >= limit && !(preferFree && cost[r] == 0)) || conflict(r, fixedNoCall, fixedNoCallCur) ||
              (nonSplitHit && ri.vecClobbered.has(r)) || (byMem && pick >= 0 && mem[r] + callCost >= mem[pick]))
            continue;
          if (cost[r] == 0)
            freeNoCall.set(r);
          if (csBest < 0 || cost[r] < cost[csBest])
            csBest = (i32)r;
        }
        // prefer highest-frequency copy partner (loop backedges over entry moves)
        double bestW = 0;
        RegSet tried;
        for (u32 h = hintAt[x]; h < hintAt[x + 1]; h++) {
          i32 r = hintReg(hints[h], inOrd[c]);
          if (r < 0 || tried.has((u32)r) || !freeNoCall.has((u32)r))
            continue;
          tried.set((u32)r);
          double w = hintWeight(x, r, inOrd[c]);
          if (w > bestW) {
            bestW = w;
            csPick = r;
          }
        }
        for (u32 pass = avoid ? 0 : 1; pass < 2 && csPick < 0; pass++)
          for (u32 r : ord(c))
            if (freeNoCall.has(r) && (pass || !inSub(r))) {
              csPick = (i32)r;
              break;
            }
        if (csPick < 0)
          csPick = csBest;
        if (csPick >= 0) {
          pick = csPick;
          callSplit[x] = 1;
          effWeight[x] = weight[x] - saveCost;
          ev = -1;
          xMem = false;
          alt = callCost;
        }
      }
    }
  }
  if (save > 0 && pick < 0 && ev < 0 && !xMem)
    return -1;
  if (pick < 0 && ev >= 0)
    return ev;
  if (pick < 0) {
    spillTo(x);
    return xMem ? -2 : -1;
  }
  return pick;
}

void Allocator::linearScan() {
  Vec<Ranges>& live = sc.live;
  Vec<u32>& order = sc.order;
  order.clear();
  order.reserve(nv);
  Ranges* liveP = live.p;
  bool sorted = true;
  u32 prevStart = 0, maxStart = 0;
  for (u32 x = 0; x < nv; x++)
    if (liveP[x].n) {
      u32 s = liveP[x].start();
      if (order.n && s < prevStart)
        sorted = false;
      prevStart = s;
      if (s > maxStart)
        maxStart = s;
      order.pushFast(x);
    }
  // stable sort by start position (preserves vreg id order on ties): O(N) counting/radix sort
  if (!sorted && order.n > 1) {
    if (maxStart <= 16 * order.n + 256) {
      static thread_local Vec<u32> cnt, tmp;
      cnt.assign(maxStart + 2, 0);
      u32* cp = cnt.p;
      for (u32 k = 0; k < order.n; k++)
        cp[liveP[order.p[k]].start() + 1]++;
      for (u32 s = 1; s <= maxStart + 1; s++)
        cp[s] += cp[s - 1];
      tmp.resize(order.n);
      u32* tp = tmp.p;
      for (u32 k = 0; k < order.n; k++) {
        u32 x = order.p[k];
        tp[cp[liveP[x].start()]++] = x;
      }
      memcpy(order.p, tp, (size_t)order.n * sizeof(u32));
      if (cnt.cap > 65536)
        cnt.reset();
      if (tmp.cap > 65536)
        tmp.reset();
    } else {
      static thread_local Vec<u32> tmp;
      tmp.resize(order.n);
      u32 c0[256] = {}, c1[256] = {}, c2[256] = {}, c3[256] = {};
      for (u32 k = 0; k < order.n; k++) {
        u32 s = liveP[order.p[k]].start();
        c0[s & 255]++;
        c1[(s >> 8) & 255]++;
        c2[(s >> 16) & 255]++;
        c3[s >> 24]++;
      }
      u32* cs[4] = {c0, c1, c2, c3};
      u32* src = order.p;
      u32* dst = tmp.p;
      for (u32 pass = 0; pass < 4; pass++) {
        u32 sh = pass * 8;
        if (pass && !(maxStart >> sh))
          break;
        u32* c = cs[pass];
        u32 sum = 0;
        for (u32 i = 0; i < 256; i++) {
          u32 v = c[i];
          c[i] = sum;
          sum += v;
        }
        for (u32 k = 0; k < order.n; k++) {
          u32 x = src[k];
          dst[c[(liveP[x].start() >> sh) & 255]++] = x;
        }
        std::swap(src, dst);
      }
      if (src != order.p)
        memcpy(order.p, src, (size_t)order.n * sizeof(u32));
      if (tmp.cap > 65536)
        tmp.reset();
    }
  }
  Vec<i32>& assign = sc.assign;
  Vec<i32>& spill = sc.spill;
  Vec<u8>& callSplit = sc.callSplit;
  Vec<double>& effWeight = sc.effWeight;
  assign.resize(nv);
  spill.resize(nv);
  callSplit.resize(nv);
  effWeight.resize(nv);
  // RegInfo::scratchFree: a class's scratch registers are allocated too,
  // unless a value of the class spills, then it runs again without them;
  // caller saved ones before the first callee saved register, the others last
  Vec<u32>* ordS = sc.ordS;
  for (u32 c = 0; c < RC_COUNT; c++) {
    ordS[c].clear();
    const Vec<u32>& o = f.order[c].n ? f.order[c] : ri.order[c];
    if (!f.level || !o.n || !ri.scratchFree[c] || ri.scratch[c][0] == ri.scratch[c][1] || sp.noTemps[c])
      continue;
    u32 at = 0;
    while (at < o.n && (f.jitCC || !ri.calleeSaved.has(o[at])))
      at++;
    for (u32 j = 0; j <= o.n; j++) {
      for (u32 k = 0; k < countof(ri.scratch[c]) && j == at; k++)
        if (ri.scratchFree[c] >> k & 1 && !ri.calleeSaved.has(ri.scratch[c][k]))
          ordS[c].push(ri.scratch[c][k]);
      if (j < o.n)
        ordS[c].push(o[j]);
    }
    for (u32 k = 0; k < countof(ri.scratch[c]); k++)
      if (ri.scratchFree[c] >> k & 1 && ri.calleeSaved.has(ri.scratch[c][k]))
        ordS[c].push(ri.scratch[c][k]);
    withScratch[c] = 1;
  }
  Vec<u32>& restricted = sc.restricted;
  restricted.clear();
  if (f.vsub.n)
    for (u32 x : order)
      if (x < f.vsub.n && f.vsub[x])
        restricted.push(x);
  Occupied* occ = sc.occ;
  Vec<u32>& liveEnd = sc.liveEnd;
  Vec<u32>& hintAt = sc.hintAt;
  Vec<u32>& hints = sc.hints;
  sc.mark.assign(nv, 0);
  sc.marks = 0;
  liveEnd.resize(nv);
  for (u32 x = 0; x < nv; x++)
    if (live[x].n)
      liveEnd[x] = live[x].end();
  u32 lastUse[NPHYS], partnerCur[NPHYS], fixedCur[NPHYS], fixedNoCallCur[NPHYS], callsCur;
  double cost[NPHYS], mem[NPHYS];
  bool brief[RC_COUNT] = {};  // classes with registers in RegInfo::shortEnc; an order all of MFunc's is a choice already
  if (!f.baseline)
    for (u32 c = 0; c < RC_COUNT; c++)
      for (u32 r : ri.order[c])
        brief[c] |= ri.shortEnc.has(r);
  for (bool again = true; again;) {
    RegSet inOrd[RC_COUNT], used, occupied;
    u32 usedCS[RC_COUNT] = {};
    auto markUsed = [&](u32 r) {
      if (!used.has(r)) {
        used.set(r);
        if (ri.calleeSaved.has(r))
          usedCS[ri.cls[r]]++;
      }
    };
    bool windowUsed = false;
    for (u32 c = 0; c < RC_COUNT; c++)
      for (u32 r : ord((u8)c))
        inOrd[c].set(r);
    assign.fill(-1);
    spill.fill(-1);
    for (Vec<i32>& v : sc.spare)
      v.clear();
    callSplit.fill(0);
    sc.vdom.assign(nv, -2);
    sc.frameAt.clear();
    for (u32 p : sc.frameAt0)
      sc.frameAt.push(p);
    sc.frameSum = sc.frameSum0;
    u32 maxR = 0;
    for (u32 w = 0; w < countof(prevAlloc.w); w++) {
      u64 m = prevAlloc.w[w];
      for (u32 c = 0; c < RC_COUNT; c++)
        m |= inOrd[c].w[w];
      if (m)
        maxR = w * 64 + 64 - (u32)__builtin_clzll(m);
    }
    for (u32 r = 0; r < maxR; r++)
      for (u32 a : ri.alias[r])
        if (a + 1 > maxR)
          maxR = a + 1;
    for (u32 r = 0; apart && r < maxR; r++) {
      sc.saveAt[r].clear();
      sc.saveSum[r] = 0;
    }
    if (!f.baseline) {
      for (u32 r = 0; r < maxR; r++)
        sc.partners[r].clear();
      for (u32 x : order)
        for (u32 h = hintAt[x]; h < hintAt[x + 1]; h++)
          if (!isVreg(hints[h]) && hints[h] < maxR && ri.shortEnc.has(hints[h]))
            sc.partners[hints[h]].push(live[x].start());
    }
    for (u32 x = 0; x < nv; x++)
      effWeight[x] = sc.weight[x];
    f.slots.resize(slots0);
    Range front[NPHYS];  // the first range in occ of each register, NONE if it has none
    for (u32 r = 0; r < maxR; r++) {
      occ[r].v.clear();
      occ[r].past.clear();
      occ[r].cur = 0;
      memset(occ[r].hinted, 0, sizeof(occ[r].hinted));
      front[r] = Range{NONE, NONE};
      lastUse[r] = 0;
      partnerCur[r] = 0;
      fixedCur[r] = 0;
      fixedNoCallCur[r] = 0;
    }
    callsCur = 0;
    u32 restLo = 0, maxLastUse = 0;
    auto look = [&](u32 r) {
      const Occupied& o = occ[r];
      front[r] = o.cur < o.v.n ? Range{o.v[o.cur].s, o.v[o.cur].e} : Range{NONE, NONE};
    };
    for (u32 x : order) {
      const Ranges& ix = liveP[x];
      u32 pos = ix.start(), end = liveEnd.p[x];
      u8 c = f.vclass[x];
      RegSet knownBlocked;
      bool keep = false;  // a value with copy partners waits in a register
      for (u32 w = 0; w < countof(occupied.w); w++)
        for (u64 m = occupied.w[w]; m; m &= m - 1) {
          u32 r = w * 64 + (u32)__builtin_ctzll(m);
          if (front[r].e < pos) {
            Occupied& o = occ[r];
            for (; o.cur < o.v.n && o.v[o.cur].e < pos; o.cur++) {
              const Occupied::Held& h = o.v[o.cur];
              o.past.pushFast(h);
              lastUse[r] = h.e;
              if (h.e > maxLastUse)
                maxLastUse = h.e;
              o.hinted[f.vclass[h.y]] -= h.e == liveEnd[h.y] && hintAt[h.y] < hintAt[h.y + 1];
            }
            look(r);
          }
          if (front[r].s <= pos) {
            knownBlocked.set(r);
            for (u32 a : ri.alias[r])
              knownBlocked.set(a);
          } else if (front[r].s == NONE)
            occupied.clr(r);
          else
            keep |= occ[r].hinted[c] != 0;
        }
      RegSet tested = knownBlocked;
      bool callsChecked = !calls.n;
      bool callHit = false;
      auto checkFree = [&](u32 r) -> bool {
        if (tested.has(r))
          return !knownBlocked.has(r);
        tested.set(r);
        if (!callsChecked) {
          callsChecked = true;
          callHit = ix.intersectFrom(calls, callsCur) != NONE;
        }
        if (callHit && (callClobSet.has(r) || vecCall(c, r))) {
          knownBlocked.set(r);
          return false;
        }
        auto hitFixed = [&](u32 reg) {
          if (fixedCur[reg] < fixed[reg].n) {
            Range fr = fixed[reg][fixedCur[reg]];
            if ((fr.e < pos || fr.s <= end) && ix.intersectFrom(fixed[reg], fixedCur[reg]) != NONE)
              return reg != r || !ownCopies(x, r);
          }
          return false;
        };
        auto hitAny = [&](auto&& fn) {
          if (fn(r))
            return true;
          for (u32 a : ri.alias[r])
            if (fn(a))
              return true;
          return false;
        };
        if (hitAny(hitFixed)) {
          knownBlocked.set(r);
          return false;
        }
        if (hitAny([&](u32 reg) { return front[reg].s <= end && (ix.n == 1 || occ[reg].meets(ix)); })) {
          knownBlocked.set(r);
          return false;
        }
        return true;
      };
      auto saveOf = [&](u32 r) { return (f.baseline || f.jitCC || !ri.calleeSaved.has(r)) ? 0.0 : apart ? openCost(x, r)
                                                                                                        : frameSave(x, r, used, usedCS); };
      // a register free for the whole interval, the highest-frequency copy
      // partner's first; a physical partner only from the order of this pass
      i32 pick = -1;
      if (hintAt[x] < hintAt[x + 1]) {
        double best = 0;
        RegSet tried;
        for (u32 h = hintAt[x]; h < hintAt[x + 1]; h++) {
          i32 r = hintReg(hints[h], inOrd[c]);
          if (r < 0 || tried.has((u32)r) || !allowed(x, (u32)r) || !checkFree((u32)r))
            continue;
          tried.set((u32)r);
          double w = hintWeight(x, r, inOrd[c]);
          if (w > best && (callHit || !keptOut(x, (u32)r))) {
            best = w;
            pick = r;
          }
        }
      }
      bool avoid = false;
      if (pick < 0) {
        // an unrestricted vreg overlapping restricted ones leaves them as many
        // registers of their subset where another one is free; also leave registers that
        // copy-hinted intervals in a hole hold, so their partners can coalesce into them
        if (restLo < restricted.n && !(x < f.vsub.n && f.vsub[x])) {
          while (restLo < restricted.n && liveEnd[restricted[restLo]] < pos)
            restLo++;
          if (restLo < restricted.n && live[restricted[restLo]].start() <= end) {
            u32 room = 0;
            for (u32 r : ord(c))
              room += inSub(r) && allowed(x, r) && checkFree(r);
            for (u32 k = restLo; k < restricted.n && room && !avoid; k++) {
              u32 y = restricted[k];
              if (live[y].start() > end)
                break;
              if (liveEnd[y] < pos)
                continue;
              avoid = ix.intersect(live[y]) != NONE && !--room;
            }
          }
        }
        // classes of Target::spreadRegs: the least recently used of those that
        // need no save (no callee saved or scratch register not in use yet), so
        // scheduling and in-order units meet fewer anti and output dependences; copy
        // related vregs keep the first fit, which their partners may share,
        // unless float or vector ones all in one block and x first (two-address
        // copies); not the x87 stack, whose stackifier reorders by fxch instead
        bool spread = !f.baseline && (T.spreadRegs >> c & 1) && c != RC_X87 &&
                      (hintAt[x] == hintAt[x + 1] || (c != RC_INT && local(ix)));
        for (u32 h = hintAt[x]; h < hintAt[x + 1] && spread; h++)
          spread = isVreg(hints[h]) && assign[hints[h] - VREG0] < 0 && local(live[hints[h] - VREG0]) &&
                   blockOf(live[hints[h] - VREG0].start()) == blockOf(pos);
        bool inLoop = spread && freqs.depth[blockOf(pos)] > 0;
        // of registers as cheap one that the defining instruction reads last, which it may write over,
        // then one of shorter encodings that no copy partner to come would like, then the first
        auto rank = [&](u32 r) {
          if (lastUse[r] + 1 == pos)
            return 3u;
          if (f.baseline)
            return 1u;
          const Vec<u32>& at = sc.partners[r];
          u32& k = partnerCur[r];
          while (k < at.n && at[k] <= pos)
            k++;
          return ri.shortEnc.has(r) && (k == at.n || at[k] > end) ? 2u : 1u;
        };
        bool hasJustFreed = maxLastUse + 1 == pos;
        for (u32 pass = avoid || keep ? 0 : 1; pass < 2 && pick < 0; pass++) {
          RegSet candMask;
          u64 anyCand = 0;
          for (u32 w = 0; w < countof(inOrd[c].w); w++)
            anyCand |= candMask.w[w] = inOrd[c].w[w] & ~knownBlocked.w[w];
          if (!anyCand)
            break;
          i32 lru = -1, lruSave = -1, low = -1;
          u32 at = 0, atSave = 0;
          bool lruPref = false;
          u32 fit = 0;
          double lowCost = 0;
          for (u32 r : ord(c)) {
            if (!candMask.hasFast(r))
              continue;
            candMask.w[r >> 6] &= ~(1ull << (r & 63));
            if (fit) {
              if ((fit == 2 && lastUse[r] + 1 != pos) || ri.calleeSaved.hasFast(r) != ri.calleeSaved.hasFast((u32)pick) || rank(r) <= fit)
                continue;
            }
            if ((pass || ((!avoid || !inSub(r)) && !occ[r].hinted[c])) && allowed(x, r) && checkFree(r)) {
              if (pick < 0)
                pick = (i32)r;
              // of the callee-saved registers the one that costs the least to save
              double oc = (f.baseline || f.jitCC) ? 0.0 : apart         ? openCost(x, r)
                                                      : used.hasFast(r) ? frameSave(x, r, used, usedCS)
                                                                        : 0.0;
              if (!spread) {
                if (sc.zeroBase[x] && ri.needsDisp.hasFast(r))
                  continue;
                if (oc > 0) {
                  if (low < 0 || oc < lowCost) {
                    low = (i32)r;
                    lowCost = oc;
                  }
                  continue;
                }
                pick = (i32)r;
                fit = rank(r);
                if (fit == 3 || !brief[c] || (fit == 2 && !hasJustFreed))
                  break;
                if (fit == 1 && !hasJustFreed) {
                  if (f.baseline)
                    break;
                  bool pickCS = ri.calleeSaved.hasFast((u32)pick);
                  u64 moreShort = 0;
                  for (u32 w = 0; w < countof(candMask.w); w++)
                    moreShort |= candMask.w[w] & ri.shortEnc.w[w] & (pickCS ? ri.calleeSaved.w[w] : ~ri.calleeSaved.w[w]);
                  if (!moreShort)
                    break;
                }
                continue;
              }
              u32 fe = fixedCur[r] ? fixed[r][fixedCur[r] - 1].e : 0;
              if (callsCur && allocCallerSaved.has(r) && calls[callsCur - 1].e > fe)
                fe = calls[callsCur - 1].e;
              u32 u = fe > lastUse[r] ? fe : lastUse[r];
              // last read by the defining instruction itself: no anti dependence
              // (after the registers never used)
              if (u + 1 == pos)
                u = 1;
              bool isScr = false;
              for (u32 k = 0; k < countof(ri.scratch[c]); k++)
                isScr |= r == ri.scratch[c][k];
              bool save = (!f.jitCC && ri.calleeSaved.has(r)) || (f.window.has(r) && !windowUsed) || isScr;
              // RegInfo::shortEnc first, then the least recently used
              bool p = ri.shortEnc.has(r) || (c == RC_FP && T.spreadFP);
              if (((used.has(r) && oc <= 0) || !save) && (lru < 0 || p > lruPref || (p == lruPref && u < at))) {
                lru = (i32)r;
                at = u;
                lruPref = p;
              } else if (inLoop && !isScr && ri.calleeSaved.has(r) && !f.window.has(r) && (lruSave < 0 || u < atSave)) {
                lruSave = (i32)r;
                atSave = u;
              }
            }
          }
          // in a loop, break immediate anti dependences (last use within 3 insts)
          // before reusing the same register: try inactive registers in pass 1,
          // or open an unused callee-saved register once for the whole loop
          if (inLoop && lru >= 0 && at > 1 && at + 6 >= pos) {
            if (!pass && !avoid) {
              pick = -1;
              continue;
            }
            if (lruSave >= 0 && atSave < at)
              lru = lruSave;
          }
          if (lru >= 0)
            pick = lru;
          if (!fit && low >= 0)
            pick = low;
          // none without saves but those left to the partners: these too
          if (!pass && pick >= 0 && saveOf((u32)pick) > 0)
            pick = -1;
        }
      }
      // what opening pick, a callee-saved register, costs: weighed against the value in
      // memory or stored around a call (pickSpillOrCallSplit)
      double save = pick >= 0 ? saveOf((u32)pick) : 0;
      bool free = pick >= 0;
      if (save > 0 && !f.size && f.level) {
        i32 r = pickSpillOrCallSplit(x, c, pos, end, false, inOrd, fixedCur, fixedNoCallCur, callsCur, cost, mem, save);
        if (r == -2)
          continue;
        free = r < 0;
        pick = free ? pick : r;
      }
      if (pick < 0)
        pick = pickSpillOrCallSplit(x, c, pos, end, avoid, inOrd, fixedCur, fixedNoCallCur, callsCur, cost, mem, 0);
      if (pick < 0)
        continue;
      if (!free)
        evict(x, (u32)pick);
      assign[x] = pick;
      markUsed((u32)pick);
      saveFor(x, (u32)pick);
      windowUsed |= f.window.has((u32)pick);
      occ[pick].add(ix, x);
      occ[pick].hinted[c] += hintAt[x] < hintAt[x + 1];
      occupied.set((u32)pick);
      look((u32)pick);
    }
    // a temporary of one instruction without a register: the class reserves its scratch registers
    again = false;
    for (u32 x : order)
      if (assign[x] < 0 && sp.temp[x] == TEMP_ONE && withScratch[f.vclass[x]]) {
        withScratch[f.vclass[x]] = 0;
        sp.noTemps[f.vclass[x]] = 1;
        again = true;
      }
    // spill code of a class takes its scratch registers (a class allocating
    // them rewrites its spilled values instead): classes sharing their
    // storage (the same registers or RegInfo::alias) leave theirs unallocated
    for (u32 x : order)
      for (u32 c = 0; c < RC_COUNT && assign[x] < 0 && !withScratch[f.vclass[x]]; c++)
        for (u32 k = 0; k < countof(ri.scratch[c]) && withScratch[c] && c != f.vclass[x]; k++)
          for (u32 j = 0; j < countof(ri.scratch[f.vclass[x]]); j++)
            if (overlaps(ri.scratch[f.vclass[x]][j], ri.scratch[c][k])) {
              withScratch[c] = 0;
              sp.noTemps[c] = 1;
              again = true;
              break;
            }
    bool inMemory = false;
    for (u32 x : order)
      inMemory |= assign[x] < 0;
    if (!again && f.level && !f.baseline && (sc.copies.n || apart || inMemory)) {
      // Post-scan copy recoloring: linear scan visits intervals in start-position
      // order, so an earlier vreg (e.g. a pre-dispatch phi) cannot see the
      // register later assigned to a call-crossing copy partner. Recolor vregs
      // (including callSplit ones) to a free copy-partner register when it
      // strictly increases coalesced weight.
      for (u32 r = 0; r < maxR; r++)
        occ[r].rewind([&](u32 y) { return assign[y] == (i32)r; });
      auto regFree = [&](u32 x, u8 c, u32 r, bool callHit, bool& newSplit) -> bool {
        if (!inOrd[c].has(r) || !allowed(x, r))
          return false;
        const Ranges& ix = liveP[x];
        if (keptOut(x, r) && !callHit)
          return false;
        if (!used.has(r) && ((!f.jitCC && ri.calleeSaved.has(r)) || (f.window.has(r) && !windowUsed)))
          return false;
        if (!f.jitCC && ri.calleeSaved.has(r) && apart && openCost(x, r) > 0)
          return false;
        bool isSplit = callSplit[x] != 0;
        bool clob = callHit && (callClobSet.has(r) || vecCall(c, r) ||
                                (partClob.has(r) && fixed[r].n && ix.intersect(fixed[r]) != NONE));
        if (clob && !isSplit)
          return false;
        if (isSplit && clob && c == RC_VEC && nonSplitCalls.n && ix.intersect(nonSplitCalls) != NONE)
          return false;
        auto conflicts = [&](u32 q, const Ranges* fix) {
          return (fix[q].n && ix.intersect(fix[q]) != NONE && (fix != fixed || q != r || !ownCopies(x, r))) || occ[q].meets(ix);
        };
        const Ranges* fix = clob ? fixedNoCall : fixed;
        if (conflicts(r, fix))
          return false;
        for (u32 a : ri.alias[r])
          if (conflicts(a, fix))
            return false;
        newSplit = clob;
        return true;
      };
      auto moveTo = [&](u32 x, u32 r) {
        i32 old = assign[x];
        assign[x] = (i32)r;
        if (old >= 0)
          occ[old].remove(live[x]);
        occ[r].add(live[x], x);
        markUsed(r);
        saveFor(x, r);
      };
      // Second chance (Traub, Holloway and Smith, PLDI 1998): a value left in memory takes a
      // register where the accesses that saves outweigh those its holders get (not by weights)
      if (f.level && inMemory) {
        Vec<u32>& second = sc.second;
        second.clear();
        for (u32 x : order)
          if (assign[x] < 0 && live[x].n && sp.temp[x] != TEMP_ONE && !sc.remat[x] && sc.weight[x] != HUGE_VAL && withScratch[f.vclass[x]])
            second.push(x);
        // (a temporary has its value from or stores it to its slot already)
        auto inMem = [&](u32 y) { return sc.useFreq[y] + (sc.remat[y] ? 0 : sp.temp[y] ? -sc.defFreq[y]
                                                                                       : sc.defFreq[y]); };
        msort(second, [&](u32 a, u32 b) { return inMem(a) > inMem(b); });
        // the stores and loads around the calls y lives through
        auto aroundCalls = [&](u32 y) {
          double freq = 0;
          if (calls.n && live[y].intersect(calls) != NONE)
            eachCrossed(y, [&](u32 k) { freq += sc.callSites[k].freq; });
          return sc.remat[y] ? sc.defFreq[y] + freq : 2.0 * freq;
        };
        // what the values of q cost that x would put out, false: x cannot take q
        auto holders = [&](u32 x, u32 q, const Ranges* fix, double& sum) {
          if (fix[q].n && live[x].intersect(fix[q]) != NONE)
            return false;
          return eachHolder(x, q, [&](u32 y) {
            sum += inMem(y) - (callSplit[y] ? aroundCalls(y) : 0);
            return sc.weight[y] != HUGE_VAL && sp.temp[y] != TEMP_ONE;
          });
        };
        for (u32 x : second) {
          u8 c = f.vclass[x];
          const Ranges& ix = live[x];
          bool callHit = calls.n && ix.intersect(calls) != NONE;
          double callCost = callHit ? aroundCalls(x) : 0, best = 0;
          bool canSplit = callCost > 0 && callCost < inMem(x) && !sc.intoPad[x] && (c != RC_VEC || T.vecSpills());
          i32 pick = -1;
          bool pickSplit = false;
          for (u32 r : ord(c)) {
            bool clob = callHit && (callClobSet.has(r) || (partClob.has(r) && fixed[r].n && ix.intersect(fixed[r]) != NONE) || vecCall(c, r));
            if (!inOrd[c].has(r) || !allowed(x, r) || (keptOut(x, r) && !callHit) || (clob && !canSplit) ||
                (!used.has(r) && ((!f.jitCC && ri.calleeSaved.has(r)) || f.window.has(r))) || (!f.jitCC && ri.calleeSaved.has(r) && apart && openCost(x, r) > 0) ||
                (clob && c == RC_VEC && nonSplitCalls.n && ix.intersect(nonSplitCalls) != NONE))
              continue;
            const Ranges* fix = clob ? fixedNoCall : fixed;
            double sum = clob ? callCost : 0;
            bool ok = holders(x, r, fix, sum);
            for (u32 a : ri.alias[r])
              ok = ok && holders(x, a, fix, sum);
            if (ok && inMem(x) - sum > best) {
              best = inMem(x) - sum;
              pick = (i32)r;
              pickSplit = clob;
            }
          }
          if (pick < 0)
            continue;
          if (spill[x] >= 0)
            sc.spare[c].push(spill[x]);
          spill[x] = -1;
          evict(x, (u32)pick);
          for (u32 a : ri.alias[(u32)pick])
            evict(x, a);
          moveTo(x, (u32)pick);
          callSplit[x] = pickSplit;
          effWeight[x] = sc.weight[x] * (pickSplit ? 1 - callCost / inMem(x) : 1);
        }
      }
      for (u32 pass = 0; pass < 3; pass++) {
        bool changed = false;
        for (u32 k = order.n; k--;) {
          u32 x = order[k];
          if (assign[x] < 0 || hintAt[x] == hintAt[x + 1])
            continue;
          u8 c = f.vclass[x];
          u32 cur = (u32)assign[x];
          double bestW = hintWeight(x, (i32)cur, inOrd[c]);
          RegSet tried;
          tried.set(cur);
          i32 bestR = -1;
          bool bestSplit = callSplit[x] != 0;
          i8 callHit = calls.n ? -1 : 0;
          for (u32 h = hintAt[x]; h < hintAt[x + 1]; h++) {
            u32 p = hints[h];
            if (p == VREG0 + x)
              continue;
            i32 r = hintReg(p, inOrd[c]);
            if (r < 0 || tried.has((u32)r))
              continue;
            tried.set((u32)r);
            double w = hintWeight(x, r, inOrd[c]);
            if (w <= bestW)
              continue;
            if (callHit < 0)
              callHit = liveP[x].intersect(calls) != NONE ? 1 : 0;
            bool ns = false;
            if (regFree(x, c, (u32)r, callHit != 0, ns)) {
              bestW = w;
              bestR = r;
              bestSplit = ns;
            }
          }
          if (bestR >= 0) {
            moveTo(x, (u32)bestR);
            callSplit[x] = bestSplit ? 1 : 0;
            changed = true;
          }
        }
        if (!changed)
          break;
      }
    }
  }
  for (u32 x : order)
    if (assign[x] < 0 && sc.pinned[x])
      fatal("internal: no register for the def of a branch in '%s'", S(f.name));
}

void Allocator::rewriteLoopSpills(Vec<u8>& split) {
  Vec<Ranges>& live = sc.live;
  Vec<i32>& assign = sc.assign;
  Vec<u8>& remat = sc.remat;
  Vec<i32>& rdefIdx = sc.rdefIdx;
  Vec<MInst>& rematDefs = sc.rematDefs;
  bool needRemat = false;
  for (u32 x = 0; x < nv && !needRemat; x++)
    needRemat = split[x] && remat[x];
  if (needRemat) {
    rematDefs.resize(sc.rematLoc.n);
    for (u32 x = 0; x < nv; x++)
      if (split[x] && remat[x]) {
        Pair<u32, u32> loc = sc.rematLoc[(u32)rdefIdx[x]];
        rematDefs[(u32)rdefIdx[x]] = f.blocks[loc.first].insts[loc.second];
      }
  }
  Vec<double>& weight = sc.weight;
  Vec<double>& raw = sc.raw;
  Vec<u32>& first = sc.first;

  f.slots.resize(slots0);
  sp.rounds++;
  bool allowSplit = sp.rounds <= 16;
  // Split spilled vregs at loop boundaries into loop temporaries, read-only and
  // read-write when exits are clean, and store values a loop does not name around
  // it where a temporary earns more there (Callahan and Koblenz, PLDI 1991)
  const LoopNest& L = loopNest(f, T);
  Vec<Vec<LoopTempSpec>> at;
  Vec<AroundLoop> around;
  if (!L.n) {
    while (sp.within.n < nv)
      sp.within.push(-1);
    static thread_local Vec<i32> slotFast;
    slotFast.assign(nv, -1);
    for (u32 x = 0; x < nv; x++)
      if (split[x] && !remat[x] && sp.home[x] >= 0)
        slotFast[x] = sp.home[x];
      else if (split[x] && !remat[x])
        slotFast[x] = (i32)allocSpillSlot(f, T, f.vclass[x]);
    spillEverywhere(f, T, sp, split, remat, rdefIdx, rematDefs, slotFast, L, at, around, live, first);
    trimVec(slotFast, 16384);
    return;
  }
  Vec<Vec<u32>> defAt, useAt, defBlocks;
  at.resize(nv);
  defAt.resize(nv);
  useAt.resize(nv);
  defBlocks.resize(nv);
  Vec<u32> us, ds, cand, chain, accBlocks;
  u32 pos = 1;
  for (u32 b = 0; b < nb; b++)
    for (const MInst& m : f.blocks[b].insts) {
      if (m.flags & MF_DBG)
        continue;
      InstOpsView ov = instOperandsView(T, f, m, us, ds);
      for (u32 j = 0; j < ov.dn; j++) {
        u32 d = ov.dp[j];
        if (isVreg(d)) {
          u32 x = d - VREG0;
          if (split[x]) {
            defAt[x].push(pos);
            defBlocks[x].push(b);
          }
        }
      }
      pos += 2;
      for (u32 j = 0; j < ov.un; j++) {
        u32 u = ov.up[j];
        if (isVreg(u)) {
          u32 x = u - VREG0;
          if (split[x])
            useAt[x].push(b);
        }
      }
    }
  while (sp.within.n < nv)
    sp.within.push(-1);
  for (u32 x = 0; x < nv; x++)
    if (split[x] && (!remat[x] || sc.rematKind[(u32)rdefIdx[x]] >= 2) &&
        !sp.temp[x] && (useAt[x].n || (allowSplit && !remat[x] && defBlocks[x].n)))
      cand.push(x);
  msort(cand, [&](u32 a, u32 b) { return weight[a] > weight[b]; });
  Vec<Vec<AroundLoop>> idle;  // by loop the values that cost less stored around it
  idle.resize(L.n);
  Vec<u64> named;
  // per loop and register the weight of the values it holds in the loop or
  // at its preheader's jump (fixed uses and claimed ones: HUGE_VAL)
  Vec<double> held, coldCallCost;
  Vec<u8> known, defd, callIn, anyCallIn;
  held.resize(L.n * NPHYS);
  coldCallCost.assign(L.n, 0.0);
  known.assign(L.n, 0);
  defd.resize(L.n);
  callIn.resize(L.n);
  anyCallIn.resize(L.n);
  auto add = [&](double* c, u32 r, double w) {
    c[r] += w;
    for (u32 a : ri.alias[r])
      c[a] += w;
  };
  Vec<LoopExit> rwExits, idleExits;
  auto heldIn = [&](u32 l) {
    double* c = &held[l * NPHYS];
    if (known[l])
      return c;
    known[l] = 1;
    for (u32 r = 0; r < NPHYS; r++)
      c[r] = 0;
    Ranges span, callSpan;
    double headerFreq = freqs.freq[L.body[l][0]];
    bool allowColdCall = f.level > 0;
    double coldCost = 0.0;
    for (u32 b : L.body[l]) {
      Range br{2 * first[b], first[b + 1] > first[b] ? 2 * first[b + 1] - 1 : 2 * first[b]};
      span.push(br);
      bool cold = allowColdCall && headerFreq > 0 && freqs.freq[b] <= 0.01 * headerFreq;
      if (!cold) {
        callSpan.push(br);
      } else if (sc.callSites.n) {
        u32 lo = lowerBoundIdx(0, sc.callSites.n, [&](u32 m) { return sc.callSites[m].pd < br.s; });
        for (u32 k = lo; k < sc.callSites.n && sc.callSites[k].pd <= br.e; k++)
          coldCost += 2.0 * sc.callSites[k].freq;
      }
    }
    if (L.pre[l] >= 0) {
      u32 P = (u32)L.pre[l];
      if (first[P + 1] > first[P]) {
        Range pr{2 * first[P + 1] - 2, 2 * first[P + 1] - 1};
        span.push(pr);
        callSpan.push(pr);
      }
    }
    span.finish();
    callSpan.finish();
    anyCallIn[l] = calls.intersect(span) != NONE;
    callIn[l] = (calls.intersect(callSpan) != NONE) || (nonSplitCalls.n && nonSplitCalls.intersect(span) != NONE);
    coldCallCost[l] = callIn[l] ? 0.0 : coldCost;
    for (u32 r = 0; r < NPHYS; r++) {
      bool fixHit = (fixedNoCall[r].n && fixedNoCall[r].intersect(span) != NONE) ||
                    (fixed[r].n && fixed[r].intersect(callSpan) != NONE);
      if (fixHit || (callIn[l] && allocCallerSaved.has(r)))
        add(c, r, HUGE_VAL);
      else if (coldCallCost[l] > 0 && allocCallerSaved.has(r))
        add(c, r, coldCallCost[l]);
    }
    double twice = L.pre[l] >= 0 ? 2 * freqs.freq[(u32)L.pre[l]] : HUGE_VAL;
    named.assign((nv + 63) / 64, 0);
    for (u32 b : L.body[l])
      for (const MInst& m : f.blocks[b].insts) {
        if (m.flags & MF_DBG)
          continue;
        InstOpsView ov = instOperandsView(T, f, m, us, ds);
        for (u32 j = 0; j < ov.dn + ov.un; j++) {
          u32 v = j < ov.dn ? ov.dp[j] : ov.up[j - ov.dn];
          if (isVreg(v))
            named[(v - VREG0) / 64] |= 1ull << ((v - VREG0) % 64);
        }
      }
    for (u32 y = 0; y < nv; y++) {
      if (assign[y] < 0 || split[y] || !live[y].n || live[y].intersect(span) == NONE)
        continue;
      double w = weight[y] == HUGE_VAL ? HUGE_VAL : raw[y];
      if (allowSplit && twice < w && !sp.temp[y] && !remat[y] && !sc.pinned[y] &&
          (f.vclass[y] != RC_VEC || T.vecSpills()) && !(named[y / 64] >> (y % 64) & 1) &&
          lv.liveIn(L.body[l][0], y) && findLoopExits(L, lv, l, y, idleExits)) {
        w = twice;
        AroundLoop& a = idle[l].add();
        a.y = y;
        a.l = l;
        a.exits = std::move(idleExits);
      }
      add(c, (u32)assign[y], w);
    }
    return c;
  };
  // The part of loop l's iterations its branches support: where the loop is left more often
  // than entered, by the edges' weights, its frequency is a floor and not their flow
  Vec<double> part;
  part.assign(L.n, -1);
  auto support = [&](u32 l) {
    if (part[l] >= 0)
      return part[l];
    double in = 0, out = 0;
    for (u32 b = 0; b < nb; b++) {
      const MBlock& B = f.blocks[b];
      bool inside = L.has(l, b);
      for (u32 k = 0; k < B.succs.n && B.weight.n == B.succs.n; k++)
        if (inside && !L.has(l, B.succs[k]))
          out += B.weight[k];
        else if (!inside && B.succs[k] == L.body[l][0])
          in += B.weight[k];
    }
    return part[l] = in < out ? in / out : 1.0;
  };
  auto nested = [&](u32 a, u32 b) { return L.has(a, L.body[b][0]) || L.has(b, L.body[a][0]); };
  for (u32 x : cand) {
    defd.fill(0);
    for (u32 p : defAt[x])
      for (i32 l = L.inner[blockOf(p)]; l >= 0; l = L.parent[(u32)l])
        defd[(u32)l] = 1;
    i32 w = sp.within[x];
    accBlocks.clear();
    for (u32 b : useAt[x])
      accBlocks.push(b);
    if (allowSplit && !remat[x])
      for (u32 b : defBlocks[x])
        accBlocks.push(b);
    for (u32 b : accBlocks) {
      bool covered = false, inside = w < 0;
      for (const LoopTempSpec& s : at[x])
        covered |= L.has(s.l, b);
      chain.clear();
      for (i32 l = L.inner[b]; l >= 0 && !covered; l = L.parent[(u32)l]) {
        if ((i32)L.body[(u32)l][0] == w) {
          inside = true;
          break;
        }
        if (!defd[(u32)l] || (allowSplit && !remat[x]))
          chain.push((u32)l);
      }
      for (u32 k = chain.n; k-- > 0 && inside && !covered;) {
        u32 l = chain[k];
        bool clash = L.pre[l] < 0;
        for (const LoopTempSpec& o : at[x])
          clash |= nested(l, o.l);
        if (clash)
          continue;
        bool rw = defd[l] != 0;
        bool liveInH = !rw || lv.liveIn(L.body[l][0], x);
        rwExits.clear();
        if (rw && !findLoopExits(L, lv, l, x, rwExits))
          continue;
        // a value of the loop alone: a temporary would be the same value
        bool outside = !rw || liveInH || rwExits.n;
        for (u32 k = 0; k < useAt[x].n && !outside; k++)
          outside = !L.has(l, useAt[x][k]);
        for (u32 k = 0; k < defBlocks[x].n && !outside; k++)
          outside = !L.has(l, defBlocks[x][k]);
        if (!outside)
          continue;
        double gain = 0;
        for (u32 u : useAt[x])
          gain += L.has(l, u) ? freqs.freq[u] : 0;
        if (rw)
          for (u32 d : defBlocks[x])
            gain += L.has(l, d) ? freqs.freq[d] : 0;
        double inside = gain;
        if (liveInH)
          gain -= freqs.freq[(u32)L.pre[l]];
        for (const LoopExit& ex : rwExits)
          gain -= freqs.freq[ex.b];
        if (gain <= 0)
          continue;
        double* c = heldIn(l);
        i32 r = -1;
        // stores around the loop are certain: the iterations its branches support must pay for them
        auto pays = [&](u32 q, double costQ) {
          for (const AroundLoop& a : idle[l])
            if (a.y != NONE && overlaps((u32)assign[a.y], q))
              return costQ < gain - inside * (1 - support(l));
          return costQ < gain;
        };
        bool noSplit = sc.intoPad[x] || (!remat[x] && f.vclass[x] == RC_VEC && !T.vecSpills());
        double bestCost = HUGE_VAL;
        for (u32 q : ord(f.vclass[x])) {
          if (!allowed(x, q))
            continue;
          bool vc = vecCall(f.vclass[x], q);
          if ((callIn[l] && vc) || (noSplit && anyCallIn[l] && (allocCallerSaved.has(q) || vc)))
            continue;
          double costQ = c[q] + (!callIn[l] && vc && !allocCallerSaved.has(q) ? coldCallCost[l] : 0.0);
          if ((r < 0 || costQ < bestCost) && pays(q, costQ)) {
            r = (i32)q;
            bestCost = costQ;
          }
        }
        if (r < 0)
          continue;
        for (AroundLoop& a : idle[l])
          if (a.y != NONE && overlaps((u32)assign[a.y], (u32)r)) {
            around.push(std::move(a));
            a.y = NONE;
          }
        for (u32 o = 0; o < L.n; o++)
          if (L.pre[o] >= 0 && nested(l, o))
            add(heldIn(o), (u32)r, HUGE_VAL);
        LoopTempSpec& spec = at[x].add();
        spec.l = l;
        spec.rw = rw;
        spec.loadInPre = liveInH;
        spec.exits = std::move(rwExits);
        covered = true;
      }
    }
  }
  // each spilled vreg its own slot, coalesced after the allocation (coalesceSlots)
  Vec<i32> slot;
  slot.assign(nv, -1);
  for (u32 x = 0; x < nv; x++)
    if (split[x] && !remat[x] && sp.home[x] >= 0)
      slot[x] = sp.home[x];
    else if (split[x] && !remat[x])
      slot[x] = (i32)allocSpillSlot(f, T, f.vclass[x]);
  spillEverywhere(f, T, sp, split, remat, rdefIdx, rematDefs, slot, L, at, around, live, first);
}

// interns a debug marker's location in dbgPool, O(1) through an open-addressed
// index (dbgHash, slot = pool index + 1, 0 empty) kept at most half full
static RIVR_NOINLINE i32 internDbg(Vec<MInst>& dbgPool, Vec<u32>& dbgHash, const MInst& dm) {
  auto hashOf = [](const MInst& m) -> u64 {
    u64 h = 0x9e3779b97f4a7c15ull;
    auto mix = [&](u64 v) { h = (h ^ v) * 0xff51afd7ed558ccdull; h ^= h >> 32; };
    mix(m.sym);
    mix(m.aux);
    mix(((u64)m.r[0] << 32) | m.r[1]);
    mix((u64)m.imm);
    mix((u32)m.coff);
    return h;
  };
  auto same = [](const MInst& o, const MInst& m) {
    return o.sym == m.sym && o.aux == m.aux && o.r[0] == m.r[0] && o.r[1] == m.r[1] && o.imm == m.imm && o.coff == m.coff;
  };
  if (dbgHash.n < 2 * (dbgPool.n + 1)) {
    u32 cap = dbgHash.n ? dbgHash.n * 2 : 64;
    while (cap < 2 * (dbgPool.n + 1))
      cap *= 2;
    dbgHash.assign(cap, 0);
    for (u32 k = 0; k < dbgPool.n; k++) {
      u32 sl = (u32)hashOf(dbgPool[k]) & (cap - 1);
      while (dbgHash[sl])
        sl = (sl + 1) & (cap - 1);
      dbgHash[sl] = k + 1;
    }
  }
  u32 mask = dbgHash.n - 1, sl = (u32)hashOf(dm) & mask;
  for (; dbgHash[sl]; sl = (sl + 1) & mask)
    if (same(dbgPool[dbgHash[sl] - 1], dm))
      return (i32)dbgHash[sl] - 1;
  dbgPool.push(dm);
  dbgHash[sl] = dbgPool.n;
  return (i32)dbgPool.n - 1;
}

RIVR_NOINLINE void Allocator::computeSplitDbg(Vec<i32>& varMap, Vec<MInst>& dbgPool, Vec<u32>& dbgHash,
                                              Vec<Vec<i32>>& dbgIn, u32& nsv) {
  u32 maxVar = 0;
  for (const MBlock& mb : f.blocks)
    for (const MInst& m : mb.insts)
      if (m.flags & MF_DBG)
        for (u32 p = 0; p < dbgPieces(m); p++)
          if (dbgKind(m, p) == DK_REG && isVreg(m.r[p]) && sc.callSplit[m.r[p] - VREG0] && sc.assign[m.r[p] - VREG0] >= 0)
            if (m.sym + 1 > maxVar)
              maxVar = m.sym + 1;
  if (!maxVar)
    return;
  varMap.assign(maxVar, -1);
  for (const MBlock& mb : f.blocks)
    for (const MInst& m : mb.insts)
      if ((m.flags & MF_DBG) && m.sym < maxVar && varMap[m.sym] < 0)
        for (u32 p = 0; p < dbgPieces(m); p++)
          if (dbgKind(m, p) == DK_REG && isVreg(m.r[p]) && sc.callSplit[m.r[p] - VREG0] && sc.assign[m.r[p] - VREG0] >= 0) {
            varMap[m.sym] = (i32)nsv++;
            break;
          }
  const Preds& preds = blockPreds(f);
  dbgIn.resize(nb);
  Vec<Vec<i32>> dbgOut;
  dbgOut.resize(nb);
  Vec<u8> done;
  done.resize(nb);
  for (u32 b = 0; b < nb; b++) {
    dbgIn[b].assign(nsv, -1);
    dbgOut[b].assign(nsv, -1);
  }
  Vec<i32> st;
  st.resize(nsv);
  // each block's markers of tracked variables, interned once: (variable, pool id)
  Vec<Vec<Pair<u32, i32>>> blockDbg;
  blockDbg.resize(nb);
  for (u32 b = 0; b < nb; b++)
    for (const MInst& m : f.blocks[b].insts)
      if ((m.flags & MF_DBG) && m.sym < varMap.n && varMap[m.sym] >= 0)
        blockDbg[b].push(makePair((u32)varMap[m.sym], internDbg(dbgPool, dbgHash, m)));
  for (bool changed = true; changed;) {
    changed = false;
    for (u32 b = 0; b < nb; b++) {
      st.fill(-1);
      bool first = true;
      if (b)
        for (u32 p : preds[b]) {
          if (!done[p])
            continue;
          for (u32 k = 0; k < nsv; k++)
            st[k] = first ? dbgOut[p][k] : st[k] == dbgOut[p][k] ? st[k]
                                                                 : -1;
          first = false;
        }
      if (b && first)
        continue;
      for (u32 k = 0; k < nsv; k++)
        dbgIn[b][k] = st[k];
      for (const Pair<u32, i32>& d : blockDbg[b])
        st[d.first] = d.second;
      bool diff = !done[b];
      for (u32 k = 0; k < nsv && !diff; k++)
        diff = dbgOut[b][k] != st[k];
      if (diff) {
        for (u32 k = 0; k < nsv; k++)
          dbgOut[b][k] = st[k];
        done[b] = 1;
        changed = true;
      }
    }
  }
}

// a marker behind the end of its vreg's live range names the register only
// while the block has not written it again
void Allocator::endDeadDbg() {
  u32 holds[NPHYS];
  bool clob = false;
  for (u32 b = 0; b < nb; b++) {
    memset(holds, 0, sizeof holds);
    u32 at = sc.first[b];
    for (MInst& m : f.blocks[b].insts) {
      if (m.flags & MF_DBG) {
        for (u32 p = 0; p < dbgPieces(m); p++) {
          if (dbgKind(m, p) != DK_REG || !isVreg(m.r[p]))
            continue;
          u32 x = m.r[p] - VREG0;
          i32 r = sc.assign[x];
          if (r >= 0 && holds[r] != m.r[p] && !(at < sc.first[b + 1] && sc.live[x].covers(2 * at)))
            setDbgKind(m, p, DK_NONE);
        }
        continue;
      }
      at++;
      sc.uses.clear();
      sc.defs.clear();
      instOperands(T, f, m, sc.uses, sc.defs, clob);
      for (u32 u : sc.uses)
        if (isVreg(u) && sc.assign[u - VREG0] >= 0)
          holds[sc.assign[u - VREG0]] = u;
      if (clob) {
        RegSet kept = f.callKnown ? callPreservedOf(f, m, ri.directCall) : f.callPreserved;
        for (u32 r = 0; r < NPHYS; r++)
          if (!kept.has(r) && (!ri.calleeSaved.has(r) || ri.vecClobbered.has(r)))
            holds[r] = 0;
      }
      for (u32 d : sc.defs) {
        i32 r = isVreg(d) ? sc.assign[d - VREG0] : (i32)d;
        if (r < 0)
          continue;
        for (u32 a : ri.alias[r])
          holds[a] = 0;
        holds[r] = d;
      }
    }
  }
}

void Allocator::rewriteOperands() {
  Vec<i32>& assign = sc.assign;
  Vec<i32>& spill = sc.spill;
  Vec<u8>& remat = sc.remat;
  Vec<i32>& rdefIdx = sc.rdefIdx;
  Vec<MInst>& rematDefs = sc.rematDefs;
  bool needRemat = false;
  for (u32 x = 0; x < nv && !needRemat; x++)
    needRemat = remat[x] && (assign[x] < 0 || sc.callSplit[x]);
  if (needRemat) {
    rematDefs.resize(sc.rematLoc.n);
    for (u32 x = 0; x < nv; x++)
      if (remat[x] && (assign[x] < 0 || sc.callSplit[x])) {
        Pair<u32, u32> loc = sc.rematLoc[(u32)rdefIdx[x]];
        rematDefs[(u32)rdefIdx[x]] = f.blocks[loc.first].insts[loc.second];
      }
  }
  Vec<Ranges>& live = sc.live;
  Vec<CallSite>& callSites = sc.callSites;

  if (sc.dbg)
    endDeadDbg();

  // rewrite operands, insert spill code; spilled operands use the scratch
  // registers of their class, a spilled def the first one like its first use
  bool anySpill = false;
  for (u32 x = 0; x < nv; x++)
    if (assign[x] >= 0)
      f.usedRegs.set((u32)assign[x]);
    else
      anySpill = true;
  Vec<i32>& emergency = sc.rwEmergency;  // the slots of registers borrowed for spilled uses
  emergency.clear();
  Vec<u32>&impUses = sc.rwImpUses, &impDefs = sc.rwImpDefs;
  Vec<u32>&splitVregs = sc.rwSplitVregs, &liveSplits = sc.rwLiveSplits;
  splitVregs.clear();
  liveSplits.clear();
  for (u32 x = 0; x < nv; x++)
    if (sc.callSplit[x] && assign[x] >= 0)
      splitVregs.push(x);
  // by call site, where in splitOver the split vregs that live across it start, ascending
  Vec<u32>&splitAt = sc.rwSplitAt, &splitOver = sc.rwSplitOver;
  splitAt.assign(callSites.n + 1, 0);
  for (u32 x : splitVregs)
    eachCrossed(x, [&](u32 k) { splitAt[k]++; });
  u32 crossed = 0;
  for (u32& n : splitAt)
    n = crossed += n;
  splitOver.resize(crossed);
  for (u32 k = splitVregs.n; k-- > 0;)
    eachCrossed(splitVregs[k], [&](u32 c) { splitOver[--splitAt[c]] = splitVregs[k]; });

  // Call saves live only from the store to the reload around one call.
  // Classes of equal size and alignment share a pool, sized by peak demand.
  Vec<u32>& callSlot = sc.rwCallSlot;
  Vec<u32> pool[RC_COUNT];
  u8 group[RC_COUNT];
  if (splitVregs.n) {
    callSlot.resize(nv);
    for (u8 c = 0; c < RC_COUNT; c++) {
      u8 g = 0;
      while (g < c && (T.spillSize(g) != T.spillSize(c) || T.spillAlign(g) != T.spillAlign(c)))
        g++;
      group[c] = g;
    }
  }
  // track active OP_DBG markers for variables referencing callSplit vregs
  Vec<i32> varMap;
  Vec<MInst> dbgPool;
  Vec<u32> dbgHash;
  Vec<Vec<i32>> dbgIn;
  u32 nsv = 0;
  if (splitVregs.n)
    computeSplitDbg(varMap, dbgPool, dbgHash, dbgIn, nsv);
  if (!anySpill && !splitVregs.n && !sp.isHome.n) {
    for (u32 b = 0; b < nb; b++) {
      MBlock& mb = f.blocks[b];
      u32 w = 0;
      for (u32 i = 0; i < mb.insts.n; i++) {
        MInst& m = mb.insts[i];
        if (m.flags & MF_DBG) {
          mapDbg(m, nullptr, callSlot);
          if (w != i)
            mb.insts[w] = m;
          w++;
          continue;
        }
        for (u32 j = 0; j < (u32)m.nd + m.nu; j++)
          if (isVreg(m.r[j]))
            m.r[j] = (u32)assign[m.r[j] - VREG0];
        u32 d, s;
        if (!(T.isCopy(m, d, s) && d == s)) {
          if (w != i)
            mb.insts[w] = m;
          w++;
        }
      }
      mb.insts.resize(w);
    }
    return;
  }
  Vec<i32> curDbg, splitDbg;
  // A call's reloads follow the instructions that take its results: a
  // register the call defines is live up to them, and a reload may need it
  // (SH-4 loads from a far slot through r0, the result register).
  Vec<MInst>& after = sc.rwAfter;
  Vec<u32>&afterRegs = sc.rwAfterRegs, &callDefs = sc.rwCallDefs, &opUses = sc.rwOpUses, &opDefs = sc.rwOpDefs;
  after.clear();
  afterRegs.clear();
  auto takesResult = [&](const MInst& m) {
    opUses.clear();
    opDefs.clear();
    bool clob = false, takes = false;
    instOperands(T, f, m, opUses, opDefs, clob);
    if (clob || !opDefs.n)
      return false;
    for (u32 pass = 0; pass < 2; pass++)
      for (u32 r : pass ? opDefs : opUses) {
        if (isVreg(r) && assign[r - VREG0] < 0)
          continue;
        u32 p = isVreg(r) ? (u32)assign[r - VREG0] : r;
        for (u32 q : afterRegs)
          if (overlaps(p, q))
            return false;
        for (u32 q : callDefs)
          takes |= !pass && !isVreg(r) && overlaps(p, q);
      }
    return takes;
  };
  auto flush = [&](Vec<MInst>& out) {
    for (MInst& x : after)
      out.push(x);
    after.clear();
    afterRegs.clear();
  };
  static thread_local Vec<MInst> rwOut;
  u32 csIdx = 0;
  for (u32 b = 0; b < nb; b++) {
    MBlock& mb = f.blocks[b];
    bool fastBlk = !(splitVregs.n && csIdx < callSites.n && callSites[csIdx].idx < sc.first[b + 1]);
    if (fastBlk) {
      for (const MInst& m : mb.insts) {
        if (m.flags & MF_DBG) {
          if (nsv) {
            fastBlk = false;
            break;
          }
          continue;
        }
        if (m.op == OP_SAFEPOINT || ((m.flags & MF_SPILL) && m.sym < sp.isHome.n && sp.isHome[m.sym])) {
          fastBlk = false;
          break;
        }
        for (u32 j = 0; j < (u32)m.nd + m.nu; j++)
          if (spilled(m.r[j])) {
            fastBlk = false;
            break;
          }
        if (!fastBlk)
          break;
      }
    }
    if (fastBlk) {
      u32 w = 0;
      for (u32 i = 0; i < mb.insts.n; i++) {
        MInst& m = mb.insts[i];
        if (m.flags & MF_DBG) {
          mapDbg(m, nullptr, callSlot);
          if (w != i)
            mb.insts[w] = m;
          w++;
          continue;
        }
        for (u32 j = 0; j < (u32)m.nd + m.nu; j++)
          if (isVreg(m.r[j]))
            m.r[j] = (u32)assign[m.r[j] - VREG0];
        u32 d, s;
        if (!(T.isCopy(m, d, s) && d == s)) {
          if (w != i)
            mb.insts[w] = m;
          w++;
        }
      }
      mb.insts.resize(w);
      continue;
    }
    rwOut.clear();
    rwOut.reserve(mb.insts.n);
    Vec<MInst>& out = rwOut;
    if (nsv) {
      curDbg.resize(nsv);
      for (u32 k = 0; k < nsv; k++)
        curDbg[k] = dbgIn[b][k];
    }
    u32 instIdx = sc.first[b];
    for (MInst m : mb.insts) {
      // debug markers are no uses, their vregs map to the final location
      if (m.flags & MF_DBG) {
        if (nsv && m.sym < varMap.n && varMap[m.sym] >= 0)
          curDbg[(u32)varMap[m.sym]] = internDbg(dbgPool, dbgHash, m);
        mapDbg(m, nullptr, callSlot);
        (after.n ? after : out).push(m);
        continue;
      }
      // behind a call: before the registers saved around it are loaded again
      if (m.op == OP_SAFEPOINT) {
        instIdx++;
        for (u32 j = m.nu; j-- > 0;) {
          if (!isVreg(m.r[j]))
            continue;
          const u32 x = m.r[j] - VREG0;
          bool saved = false;
          for (u32 r : afterRegs)
            saved |= assign[x] == (i32)r;
          if (saved || assign[x] < 0)
            safepointSlot(m, j, (u32)(saved ? callSlot[x] : spill[x]));
          else
            m.r[j] = (u32)assign[x];
        }
        out.push(m);
        continue;
      }
      if (after.n && !takesResult(m))
        flush(out);
      u32 curIdx = instIdx++;
      liveSplits.clear();
      if (splitVregs.n && csIdx < callSites.n && callSites[csIdx].idx == curIdx) {
        csIdx++;
        RegSet kept = f.callKnown ? callPreservedOf(f, m, ri.directCall) : f.callPreserved;
        u32 used[RC_COUNT] = {};
        for (u32 k = splitAt[csIdx - 1]; k < splitAt[csIdx]; k++)
          if (!kept.has((u32)assign[splitOver[k]]))
            liveSplits.push(splitOver[k]);
        for (u32 x : liveSplits) {
          if (remat[x])
            continue;
          u8 c = f.vclass[x], g = group[c];
          if (used[g] == pool[g].n)
            pool[g].push(allocSpillSlot(f, T, c));
          callSlot[x] = pool[g][used[g]++];
        }
      }
      // spill code of a home slot again on the register (or scratch) of its vreg
      if (m.flags & MF_SPILL && m.sym < sp.isHome.n && sp.isHome[m.sym]) {
        u32 v = isSpillLoad(m) ? m.r[0] : (u32)spillStoreReg(m);
        if (!isVreg(v))
          out.push(m);
        else if (spilled(v)) {
          u8 c = f.vregClass(v);
          u32 s = ri.scratch[c][0];
          if (m.nd) {
            emitAccess(out, f, T, true, s, m.sym, m, c);
            emitAccess(out, f, T, false, s, (u32)spill[v - VREG0], m, c);
          } else {
            emitReload(out, s, v, m);
            emitAccess(out, f, T, false, s, m.sym, m, c);
          }
        } else
          emitAccess(out, f, T, m.nd, loc(v), m.sym, m, f.vregClass(v));
        continue;
      }
      // a copy with one side in memory is a single load or store
      u32 cd, cs;
      // a rematerialized constant's definition is dropped
      if (m.nd == 1 && spilled(m.r[0]) && remat[m.r[0] - VREG0])
        continue;
      if (T.isCopy(m, cd, cs) && spilled(cd) && spilled(cs) && !remat[cs - VREG0] && spill[cd - VREG0] == spill[cs - VREG0])
        continue;
      if (T.isCopy(m, cd, cs) && spilled(cd) != spilled(cs) && ri.classOf(f, cd) == ri.classOf(f, cs)) {
        if (spilled(cs))
          emitReload(out, loc(cd), cs, m);
        else
          emitStore(out, loc(cs), (u32)spill[cd - VREG0], f.vregClass(cd), m);
        continue;
      }
      for (u32 x : liveSplits)
        if (!remat[x])
          emitStore(out, (u32)assign[x], callSlot[x], f.vclass[x], m);
      splitDbg.clear();
      if (nsv && liveSplits.n) {
        for (u32 k = 0; k < nsv; k++) {
          if (curDbg[k] < 0)
            continue;
          const MInst& dm = dbgPool[(u32)curDbg[k]];
          bool hit = false;
          for (u32 p = 0; p < dbgPieces(dm) && !hit; p++)
            if (dbgKind(dm, p) == DK_REG && isVreg(dm.r[p]))
              for (u32 sx : liveSplits)
                if (sx == dm.r[p] - VREG0) {
                  hit = true;
                  break;
                }
          if (!hit)
            continue;
          MInst pre = dm;
          for (u32 p = 0; p < dbgPieces(pre); p++)
            if (dbgKind(pre, p) == DK_REG && isVreg(pre.r[p]) && !live[pre.r[p] - VREG0].covers(2 * curIdx + 1))
              setDbgKind(pre, p, DK_NONE);
          splitDbg.push(internDbg(dbgPool, dbgHash, pre));
          if (mapDbg(pre, &liveSplits, callSlot))
            emitAt(out, pre, m);
        }
      }
      u32 k[RC_COUNT] = {};
      bool impReady = false;
      auto ensureImp = [&]() {
        if (!impReady) {
          impUses.clear();
          impDefs.clear();
          bool clob = false;
          instOperands(T, f, m, impUses, impDefs, clob);
          impReady = true;
        }
      };
      // an indexed access with more spilled operands than scratch registers
      // first adds the index to the base in the first one
      if (m.index) {
        u32 ns = 0;
        for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++)
          ns += spilled(m.r[j]) && ri.classOf(f, m.r[j]) == RC_INT;
        if (ns > countof(ri.scratch[RC_INT])) {
          if (m.index != m.nd + m.nu - 1)
            fatal("internal: the index is not the last use");
          ensureImp();
          bool idxOk = true;
          for (u32 p = 0; p < 2 && idxOk; p++) {
            u32 sr = ri.scratch[RC_INT][p];
            for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++)
              if (!spilled(m.r[j]) && overlaps(sr, loc(m.r[j])))
                idxOk = false;
            for (u32 r : impUses)
              if (!isVreg(r) && overlaps(sr, r))
                idxOk = false;
          }
          if (idxOk) {
            u32 rb[2];
            for (u32 p = 0; p < countof(rb); p++) {
              u32 r = m.r[p ? m.index : m.base];
              rb[p] = spilled(r) ? ri.scratch[RC_INT][p] : loc(r);
              if (!spilled(r))
                continue;
              emitReload(out, rb[p], r, m);
            }
            emitAt(out, T.addIndex(ri.scratch[RC_INT][0], rb[0], rb[1], m.shift), m);
            m.r[m.base] = ri.scratch[RC_INT][0];
            m.nu--;
            m.index = m.base = m.shift = 0;
            k[RC_INT] = 1;
            impReady = false;
          }
        }
      }
      foldUse(
          f, T, m, [&](u32 r) { return spilled(r) && !remat[r - VREG0] ? spill[r - VREG0] : -1; },
          [&](u32 r) -> i64 {
            return spilled(r) && remat[r - VREG0] && (rematDefs[(u32)rdefIdx[r - VREG0]].flags & MF_INARG) ? rematDefs[(u32)rdefIdx[r - VREG0]].imm : -1;
          });
      const MInst orig = m;
      impReady = false;
      auto ensureOrigImp = [&]() {
        if (!impReady) {
          impUses.clear();
          impDefs.clear();
          bool clob = false;
          instOperands(T, f, orig, impUses, impDefs, clob);
          impReady = true;
        }
      };
      // more spilled uses of a class than scratch registers (fused multiply-
      // adds): another register of the class, saved around the instruction
      // in an emergency slot
      u32 nb = 0, borrowed[MI_OPS], bsave[MI_OPS];
      u8 bcls[MI_OPS];
      u32 picked[MI_OPS], npk = 0, dpicked[MI_OPS], ndpk = 0;
      auto isScratch = [&](u8 c, u32 p) {
        for (u32 s = 0; s < countof(ri.scratch[c]); s++)
          if (p == ri.scratch[c][s])
            return true;
        return false;
      };
      auto busy = [&](u32 p, u8 c) {
        if (isScratch(c, p))
          return true;
        for (u32 j = 0; j < (u32)m.nd + m.nu; j++)
          if (!spilled(orig.r[j]) && overlaps(p, loc(orig.r[j])))
            return true;
        for (u32 r : impUses)
          if (!isVreg(r) && overlaps(p, r))
            return true;
        for (u32 r : impDefs)
          if (!isVreg(r) && overlaps(p, r))
            return true;
        for (u32 q = 0; q < nb; q++)
          if (overlaps(p, borrowed[q]) || overlaps(p, bsave[q]))
            return true;
        for (u32 q = 0; q < npk; q++)
          if (overlaps(p, picked[q]))
            return true;
        for (u32 q = 0; q < ndpk; q++)
          if (overlaps(p, dpicked[q]))
            return true;
        return isScratch(ri.cls[p], p);
      };
      // a scratch register sharing storage with another operand's or implicit
      // live physical use (e.g. CC_JIT R10/R11, SYSCALL R10) is borrowed instead
      auto clash = [&](u32 p) {
        for (u32 q = 0; q < npk; q++)
          if (overlaps(p, picked[q]))
            return true;
        for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++)
          if (!spilled(orig.r[j]) && overlaps(p, loc(orig.r[j])))
            return true;
        ensureOrigImp();
        for (u32 r : impUses)
          if (!isVreg(r) && overlaps(p, r))
            return true;
        return false;
      };
      auto borrow = [&](u8 c, u32 x) {
        ensureOrigImp();
        u32 fbP = ~0u, fbSave = 0;
        u8 fbCls = c;
        u32 pt = 2 * curIdx, csz = T.spillSize(c);
        for (u32 p : f.order[c].n ? f.order[c] : ri.order[c]) {
          if (busy(p, c) || !allowed(x, p))
            continue;
          u32 sr = p;
          u8 sc = c;
          bool blocked = false;
          for (u32 y = 0; y < nv; y++) {
            if (assign[y] < 0 || !overlaps(p, (u32)assign[y]) || !live[y].covers(pt))
              continue;
            u8 yc = f.vclass[y];
            u32 ysz = T.spillSize(yc);
            if (csz && (!ysz || ysz > csz)) {
              if (yc == RC_VEC && !T.vecSpills()) {
                blocked = true;
                break;
              }
              sr = (u32)assign[y];
              sc = yc;
            }
          }
          if (blocked)
            continue;
          if (sc == c) {
            fbP = p;
            fbSave = p;
            fbCls = c;
            break;
          }
          if (fbP == ~0u) {
            fbP = p;
            fbSave = sr;
            fbCls = sc;
          }
        }
        if (fbP != ~0u) {
          while (emergency.n <= nb)
            emergency.push(-1);
          u32 sz = T.spillSize(fbCls), al = T.spillAlign(fbCls);
          if (emergency[nb] < 0 || (!sz) != (!f.slots[(u32)emergency[nb]].size) ||
              f.slots[(u32)emergency[nb]].size < sz || f.slots[(u32)emergency[nb]].align < al) {
            f.slots.push(MSlot{sz, al, 0});
            f.slots.back().scalable = !sz;
            emergency[nb] = (i32)f.slots.n - 1;
          }
          emitStore(out, fbSave, (u32)emergency[nb], fbCls, m);
          bsave[nb] = fbSave;
          bcls[nb] = fbCls;
          return borrowed[nb++] = fbP;
        }
        fatal("internal: too many spilled operands");
      };
      for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++) {
        u32 r = m.r[j];
        if (!isVreg(r))
          continue;
        u32 x = r - VREG0;
        if (assign[x] >= 0) {
          m.r[j] = (u32)assign[x];
          continue;
        }
        bool reused = false;
        for (u32 q = m.nd; q < j; q++)
          if (orig.r[q] == r) {
            m.r[j] = m.r[q];
            reused = true;
            break;
          }
        if (reused)
          continue;
        u8 c = f.vclass[x];
        while (k[c] < countof(ri.scratch[c]) && (clash(ri.scratch[c][k[c]]) || !allowed(x, ri.scratch[c][k[c]])))
          k[c]++;
        u32 s = k[c] < countof(ri.scratch[c]) ? ri.scratch[c][k[c]++] : borrow(c, x);
        emitReload(out, s, r, m);
        m.r[j] = s;
        picked[npk++] = s;
      }
      // spilled defs: one that is also read keeps the scratch register of
      // its use (an updated address), the others take the free ones
      u32 posts[MI_OPS], np = 0;
      auto defClash = [&](u32 p) {
        if (T.earlyDef(m) && clash(p))
          return true;
        for (u32 q = 0; q < ndpk; q++)
          if (overlaps(p, dpicked[q]))
            return true;
        for (u32 j = 0; j < m.nd; j++)
          if (!spilled(orig.r[j]) && overlaps(p, loc(orig.r[j])))
            return true;
        ensureOrigImp();
        for (u32 r : impDefs)
          if (!isVreg(r) && overlaps(p, r))
            return true;
        return false;
      };
      for (u32 j = 0; j < m.nd; j++) {
        u32 r = m.r[j];
        if (!isVreg(r) || assign[r - VREG0] >= 0)
          continue;
        for (u32 q = m.nd; q < (u32)m.nd + m.nu; q++)
          if (orig.r[q] == r) {
            m.r[j] = m.r[q];
            dpicked[ndpk++] = m.r[q];
            break;
          }
      }
      u32 next[RC_COUNT] = {};
      // an early def takes none of the scratch registers its uses were reloaded to
      if (T.earlyDef(m))
        for (u32 c = 0; c < RC_COUNT; c++)
          next[c] = k[c];
      for (u32 j = 0; j < m.nd; j++) {
        u32 r = orig.r[j];
        if (!isVreg(r))
          continue;
        u32 x = r - VREG0;
        if (assign[x] >= 0) {
          m.r[j] = (u32)assign[x];
          continue;
        }
        u8 c = f.vclass[x];
        if (isVreg(m.r[j])) {
          while (next[c] < countof(ri.scratch[c]) &&
                 (defClash(ri.scratch[c][next[c]]) || !allowed(x, ri.scratch[c][next[c]])))
            next[c]++;
          u32 p = next[c] < countof(ri.scratch[c]) ? ri.scratch[c][next[c]++] : borrow(c, x);
          m.r[j] = p;
          dpicked[ndpk++] = p;
        }
        if (curIdx + 1 == sc.first[b + 1] || live[x].covers(2 * (curIdx + 1)))
          posts[np++] = j;
      }
      u32 d, s;
      if (!(m.nd == 1 && (m.nu == 1 || (m.nu == 2 && m.r[1] == m.r[2])) && T.isCopy(m, d, s) && d == s))
        out.pushFast(m);
      for (u32 p = 0; p < np; p++)
        emitStore(out, m.r[posts[p]], (u32)spill[orig.r[posts[p]] - VREG0], f.vregClass(orig.r[posts[p]]), m);
      for (u32 q = 0; q < nb; q++)
        emitLoad(out, bsave[q], (u32)emergency[q], bcls[q], m);
      if (liveSplits.n) {
        bool clob;
        callDefs.clear();
        opUses.clear();
        instOperands(T, f, orig, opUses, callDefs, clob);
      }
      for (u32 x : liveSplits) {
        MInst ld = remat[x] ? rematDefs[(u32)rdefIdx[x]] : T.spillLoad((u32)assign[x], callSlot[x], f.vclass[x]);
        if (remat[x])
          ld.r[0] = (u32)assign[x];
        emitAt(after, ld, m);
        afterRegs.push((u32)assign[x]);
      }
      for (i32 id : splitDbg) {
        MInst post = dbgPool[(u32)id];
        mapDbg(post, nullptr, callSlot);
        emitAt(after, post, m);
      }
    }
    flush(out);
    mb.insts.resize(out.n);
    if (out.n)
      memcpy(mb.insts.p, out.p, (size_t)out.n * sizeof(MInst));
  }
  trimVec(rwOut, 262144);
}

// one linear scan; false after rewriting spilled vregs, to run again
[[gnu::noinline]] bool allocate(Allocator& A) {
  MFunc& f = A.f;
  AllocScratch& sc = A.sc;
  // blocks and vregs only get more
  if (!A.walked || A.nb != f.blocks.n || A.nv != f.nvregs - VREG0)
    A.walk();
  A.walked = A.restart = false;
  A.slots0 = f.slots.n;
  for (u8& c : A.withScratch)
    c = 0;
  A.weigh();
  A.linearScan();
  if (A.restart) {
    f.slots.resize(A.slots0);
    return false;
  }
  Vec<u8>& split = sc.splitMask;
  split.assign(A.nv, 0);
  bool rewrite = false;
  for (u32 x : sc.order)
    if (sc.assign[x] < 0 && A.withScratch[f.vclass[x]])
      rewrite = (split[x] = 1);
  if (rewrite) {
    A.rewriteLoopSpills(split);
    f.codeChanged();
    return false;
  }
  A.rewriteOperands();
  f.codeChanged();
  return true;
}

}  // namespace

// removes instructions whose defs are all vregs no other instruction reads,
// like address arithmetic that selection folded into its loads; stores,
// calls, branches, volatile accesses and anything defining physical registers stay
void deadDefs(MFunc& f, Target& T) {
  u32 nb = f.blocks.n, nv = f.nvregs - VREG0;
  Vec<u32>& uses = rsc.uses;
  uses.assign(nv, 0);
  Vec<u32>& us = rsc.us;
  Vec<u32>& ds = rsc.ds;
  bool clob;
  for (u32 b = 0; b < nb; b++)
    for (MInst& m : f.blocks[b].insts) {
      if (m.flags & MF_DBG)
        continue;
      InstOpsView ov = instOperandsView(T, f, m, us, ds);
      for (u32 j = 0; j < ov.un; j++)
        if (isVreg(ov.up[j]))
          uses[ov.up[j] - VREG0]++;
    }
  bool killed = false;
  for (bool again = true; again;) {
    again = false;
    for (u32 b = f.blocks.n; b-- > 0;) {
      Vec<MInst>& is = f.blocks[b].insts;
      u32 k = is.n;
      for (u32 j = is.n; j-- > 0;) {
        MInst& m = is[j];
        bool dead = false;
        if (!(m.flags & (MF_DBG | MF_VOL | MF_SIDE)) && m.nd) {
          bool maybe = true;
          if (m.op != OP_ASM) {
            for (u32 q = 0; q < m.nd; q++) {
              u32 d = m.r[q];
              if (!isVreg(d)) {
                maybe = false;
                break;
              }
              u32 self = 0;
              u32 nops = (u32)m.nd + m.nu;
              for (u32 i = 0; i < nops; i++)
                self += m.r[i] == d;
              if (uses[d - VREG0] > self) {
                maybe = false;
                break;
              }
            }
          }
          if (maybe && T.symKind(m.op) != SYM_BLOCK) {
            us.clear();
            ds.clear();
            instOperands(T, f, m, us, ds, clob);
            dead = !clob && ds.n;
            for (u32 d : ds) {
              if (!isVreg(d)) {
                dead = false;
                break;
              }
              u32 self = 0;
              for (u32 u : us)
                self += u == d;
              if (uses[d - VREG0] != self)
                dead = false;
            }
            if (dead) {
              for (u32 u : us)
                if (isVreg(u))
                  uses[u - VREG0]--;
              again = killed = true;
            }
          }
        }
        if (!dead) {
          k--;
          if (k != j)
            is[k] = m;
        }
      }
      if (k)
        for (u32 j = k; j < is.n; j++)
          is[j - k] = is[j];
      is.resize(is.n - k);
    }
  }
  if (killed)
    f.codeChanged();
}

i32 slotOf(const MFunc& f, const MInst& m, u32 first) {
  return !(m.flags & MF_DBG) && (m.flags & MF_FRAME) && m.sym >= first && m.sym < f.slots.n ? (i32)m.sym : -1;
}

struct ExitCopy {
  i64 imm;
  u16 reg, op;
  i16 src;
  u32 aux;
  u8 full;
};

struct CopyTracker {
  Target& T;
  i16 copy[NPHYS];
  u16 copyOp[NPHYS], active[NPHYS];
  u32 copyAux[NPHYS];
  u8 copyFull[NPHYS];
  i64 copyImm[NPHYS];
  u32 activeN = 0;

  explicit CopyTracker(Target& t) : T(t) {
    for (u32 i = 0; i < NPHYS; i++)
      copy[i] = -1;
  }

  bool isFullCopy(u32 cd, const MInst& m) const {
    return (T.ri.cls[cd] == RC_INT && !m.aux && !m.imm) || T.fullCopy(m);
  }
  bool aliases(u32 a, u32 b) const { return T.ri.overlaps(a, b); }
  bool isSameCopy(u32 cd, u32 cs, const MInst& m) const {
    return (copy[cd] == (i16)cs && copyOp[cd] == m.op && copyAux[cd] == m.aux && copyImm[cd] == m.imm) ||
           (copy[cs] == (i16)cd && copyFull[cs] && copyOp[cs] == m.op && copyAux[cs] == m.aux && copyImm[cs] == m.imm);
  }
  void reset() {
    for (u32 i = 0; i < activeN; i++)
      copy[active[i]] = -1;
    activeN = 0;
  }
  RIVR_NOINLINE void clobberCallCopy(const RegSet& preserved) {
    u32 k = 0;
    for (u32 i = 0; i < activeN; i++) {
      u16 a = active[i];
      u32 b = (u32)copy[a];
      bool ka = !preserved.has(a) && (!T.ri.calleeSaved.has(a) || T.ri.vecClobbered.has(a));
      bool kb = !preserved.has(b) && (!T.ri.calleeSaved.has(b) || T.ri.vecClobbered.has(b));
      if (ka || kb)
        copy[a] = -1;
      else
        active[k++] = a;
    }
    activeN = k;
  }
  RIVR_NOINLINE void setCopy(u32 cd, u32 cs, const MInst& m) {
    if (copy[cd] < 0)
      active[activeN++] = (u16)cd;
    copy[cd] = (i16)cs;
    copyOp[cd] = m.op;
    copyAux[cd] = m.aux;
    copyImm[cd] = m.imm;
    copyFull[cd] = isFullCopy(cd, m);
  }
  RIVR_NOINLINE void killOne(u32 r) {
    if (!activeN)
      return;
    u32 k = 0;
    for (u32 i = 0; i < activeN; i++) {
      u16 a = active[i];
      if (a == r || copy[a] == (i16)r)
        copy[a] = -1;
      else
        active[k++] = a;
    }
    activeN = k;
  }
  RIVR_NOINLINE void killCopy(u32 r) {
    if (!activeN)
      return;
    killOne(r);
    if (!activeN)
      return;
    for (u32 a : T.ri.alias[r])
      killOne(a);
  }
  // whether a use of m reads another register now
  RIVR_NOINLINE bool propUses(MInst& m, const Vec<u32>& defs, bool clobber) const {
    if (!activeN || clobber || m.op == OP_ASM || m.op == OP_TABLE || (m.flags & MF_DBG))
      return false;
    bool any = false;
    bool early = T.earlyDef(m) || (m.flags & MF_SIDE);
    for (u32 k = m.nd; k < (u32)m.nd + m.nu; k++) {
      u32 u = m.r[k];
      if (u >= NPHYS || copy[u] < 0 || !copyFull[u])
        continue;
      u32 src = (u32)copy[u];
      if (src >= NPHYS || !T.ri.allocatable.has(u) || !T.ri.allocatable.has(src) || T.ri.cls[src] != T.ri.cls[u])
        continue;
      bool ok = true;
      for (u32 s = 0; s < countof(T.ri.sub); s++)
        if (T.ri.sub[s].has(u) && !T.ri.sub[s].has(src)) {
          ok = false;
          break;
        }
      if (!ok)
        continue;
      for (u32 d : defs)
        if (aliases(d, u) || (early && aliases(d, src))) {
          ok = false;
          break;
        }
      if (ok) {
        m.r[k] = src;
        any = true;
      }
    }
    return any;
  }
};

static bool isBranchInst(Target& T, const MInst& m) {
  return !(m.flags & MF_DBG) && (blockJump(T, m) || (m.flags & MF_TRAP));
}

static RIVR_NOINLINE void sweepDead(MFunc& f, Target& T, const CopyTracker& ct, Vec<u32>& uses, Vec<u32>& defs, Vec<MInst>& v) {
  RegSet dead;
  u32 keep = v.n;
  for (u32 k = v.n; k-- > 0;) {
    const MInst& m = v[k];
    if (isBranchInst(T, m))
      dead = RegSet{};
    bool drop = false;
    u32 cd, cs;
    if (!(m.flags & (MF_DBG | MF_VOL | MF_SIDE)) && !m.pred && !m.cfi && T.isCopy(m, cd, cs) && cd < NPHYS && cs < NPHYS &&
        T.ri.allocatable.has(cd) && ct.isFullCopy(cd, m) && dead.has(cd))
      drop = true;
    if (!drop && !(m.flags & MF_DBG)) {
      InstOpsView ov = instOperandsView(T, f, m, uses, defs);
      // a predicated instruction may leave its defs as they were;
      // defining a sub-register does not kill an aliased super-register
      RegSet kept = ov.clobber ? (f.callKnown ? callPreservedOf(f, m, T.ri.directCall) : f.callPreserved) : RegSet{};
      for (u32 j = 0; j < ov.dn; j++) {
        u32 d = ov.dp[j];
        if (!m.pred && d < NPHYS && !(ov.clobber && kept.has(d)))
          dead.set(d);
      }
      for (u32 j = 0; j < ov.un; j++) {
        u32 u = ov.up[j];
        if (u >= NPHYS)
          continue;
        dead.clr(u);
        for (u32 a : T.ri.alias[u])
          dead.clr(a);
      }
    }
    if (!drop)
      v[--keep] = m;
  }
  if (keep) {
    u32 n = v.n - keep;
    for (u32 k = 0; k < n; k++)
      v[k] = v[keep + k];
    v.n = n;
  }
}

// a copy of a register into one that holds the same value goes, and one whose
// register the block writes before reading it, its uses reading the source
static RIVR_NOINLINE void redundantCopies(MFunc& f, Target& T) {
  if (!f.level)
    return;
  CopyTracker ct(T);
  Vec<u32>&uses = rsc.us, &defs = rsc.ds;
  struct ExitSpan {
    u32 copyOff = 0, copyLen = 0;
    bool saved = false;
  };
  const Preds& preds = blockPreds(f);
  static thread_local Vec<u8> needExit;
  static thread_local Vec<ExitSpan> exitAt;
  static thread_local Vec<ExitCopy> exitCopies;
  u32 nb = f.blocks.n;
  needExit.assign(nb, 0);
  exitAt.assign(nb, ExitSpan{});
  exitCopies.clear();
  for (u32 b = 1; b < nb; b++)
    if (preds[b].n == 1 && preds[b][0] != b)
      needExit[preds[b][0]] = 1;
  auto saveExit = [&](u32 b) {
    if (!needExit[b])
      return;
    ExitSpan& es = exitAt[b];
    es.saved = true;
    es.copyOff = exitCopies.n;
    es.copyLen = ct.activeN;
    for (u32 i = 0; i < ct.activeN; i++) {
      u16 a = ct.active[i];
      exitCopies.push(ExitCopy{ct.copyImm[a], a, ct.copyOp[a], ct.copy[a], ct.copyAux[a], ct.copyFull[a]});
    }
  };
  for (u32 bi : blockDominators(f).rpo) {
    MBlock& mb = f.blocks[bi];
    u32 pred = bi > 0 && preds[bi].n == 1 && preds[bi][0] != bi && !mb.isEhPad ? preds[bi][0] : NONE;
    if (pred != NONE && exitAt[pred].saved) {
      const ExitSpan& es = exitAt[pred];
      ct.reset();
      ct.activeN = es.copyLen;
      for (u32 i = 0; i < ct.activeN; i++) {
        const ExitCopy& c = exitCopies[es.copyOff + i];
        u16 a = c.reg;
        ct.active[i] = a;
        ct.copy[a] = c.src;
        ct.copyOp[a] = c.op;
        ct.copyAux[a] = c.aux;
        ct.copyFull[a] = c.full;
        ct.copyImm[a] = c.imm;
      }
    } else {
      ct.reset();
    }
    bool freed = false;  // a copy may have no reader left
    u32 w = 0, ni = mb.insts.n;
    for (u32 idx = 0; idx < ni; idx++) {
      MInst m = mb.insts[idx];
      if (m.op == OP_ASM) {
        ct.reset();
        mb.insts[w++] = m;
        continue;
      }
      u32 cd, cs;
      if (!(m.flags & MF_DBG) && !m.pred && T.isCopy(m, cd, cs) && cd < NPHYS && cs < NPHYS &&
          T.ri.cls[cd] == T.ri.cls[cs]) {
        if (!m.cfi && !(m.flags & (MF_VOL | MF_SIDE)) && ct.isSameCopy(cd, cs, m))
          continue;
        ct.killCopy(cd);
        if (!ct.aliases(cd, cs))
          ct.setCopy(cd, cs, m);
        mb.insts[w++] = m;
        continue;
      }
      if (!(m.flags & MF_DBG) && ct.activeN) {
        bool clobber = false;
        uses.clear();
        defs.clear();
        instOperands(T, f, m, uses, defs, clobber);
        // a tail call's target stays in the register the epilogue leaves alone
        if (m.op != T.ri.tailCall)
          freed |= ct.propUses(m, defs, clobber);
        RegSet kept = clobber ? (f.callKnown ? callPreservedOf(f, m, T.ri.directCall) : f.callPreserved) : RegSet{};
        if (clobber)
          ct.clobberCallCopy(kept);
        for (u32 d : defs)
          if (d < NPHYS && !(clobber && kept.has(d)))
            ct.killCopy(d);
      }
      mb.insts[w++] = m;
    }
    mb.insts.n = w;
    if (sideJump(T, mb.insts) == mb.insts.n)
      saveExit(bi);
    if (freed)
      sweepDead(f, T, ct, uses, defs, mb.insts);
  }
  trimVec(needExit, 16384);
  trimVec(exitAt, 16384);
  trimVec(exitCopies, 16384);
}

// Copy-related vregs whose live ranges do not intersect become one, the most frequent
// copies first (Chaitin et al., "Register allocation via coloring", 1981): the copies
// go, and a value's weight and slot are those of all it is copied through
static RIVR_NOINLINE void coalesceCopies(Allocator& A) {
  MFunc& f = A.f;
  Target& T = A.T;
  AllocScratch& sc = A.sc;
  A.walk();
  u32 nv = A.nv;
  Vec<Ranges>& live = sc.live;
  Vec<u32>&order = sc.coalOrder, &rep = sc.coalRep, &late = sc.coalLate;
  order.clear();
  for (u32 k = 0; k < sc.copies.n; k++)
    if (isVreg(sc.copies[k].p) && sc.copies[k].x < sc.copies[k].p - VREG0)
      order.push(k);
  if (!order.n)
    return;
  msort(order, [&](u32 a, u32 b) { return sc.copies[a].w > sc.copies[b].w; });
  rep.resize(nv);
  for (u32 x = 0; x < nv; x++)
    rep[x] = x;
  auto find = [&](u32 x) {
    while (rep[x] != x)
      x = rep[x] = rep[rep[x]];
    return x;
  };
  auto sub = [&](u32 x) { return x < f.vsub.n ? f.vsub[x] : (u8)0; };
  // a constant loaded again at its uses stays one unless the copy is its only use
  auto keeps = [&](u32 x, double w) { return sc.remat[x] && sc.useFreq[x] != w; };
  // the ranges a web took in since its own were merged (by vreg: 1 + their index), merged
  // themselves once their square exceeds those: many small values join a web in n^1.5
  Vec<Ranges>& more = sc.coalMore;
  u32 moreN = 0;
  late.assign(nv, 0);
  // the registers a web is copied from and to: with none in common two stay apart, each
  // for its own, and their copy moves the value between them
  Vec<RegSet>& phys = sc.coalPhys;
  phys.resize(nv);
  memset((void*)phys.p, 0, (size_t)nv * sizeof(RegSet));
  for (const CopyHint& c : sc.copies)
    if (!isVreg(c.p))
      phys[c.x].set(c.p);
  auto apart = [&](const RegSet& x, const RegSet& y) {
    bool some[2] = {}, both = false;
    for (u32 w = 0; w < countof(x.w); w++) {
      some[0] |= x.w[w] != 0;
      some[1] |= y.w[w] != 0;
      both |= (x.w[w] & y.w[w]) != 0;
    }
    return some[0] && some[1] && !both;
  };
  auto flush = [&](u32 a) {
    if (!late[a] || !more[late[a] - 1].n)
      return;
    Ranges& m = more[late[a] - 1];
    for (u32 i = 0; i < m.n; i++)
      live[a].push(m[i]);
    live[a].finish();
    m.clear();
  };
  bool any = false;
  for (u32 k : order) {
    const CopyHint& c = sc.copies[k];
    u32 a = find(c.x), b = find(c.p - VREG0);
    if (a == b || f.vclass[a] != f.vclass[b] || sub(a) != sub(b) || sc.pinned[a] || sc.pinned[b] ||
        keeps(c.x, c.w) || keeps(c.p - VREG0, c.w) || apart(phys[a], phys[b]))
      continue;
    if (live[a].n < live[b].n)
      std::swap(a, b);
    flush(b);
    if (live[a].intersect(live[b]) != NONE || (late[a] && more[late[a] - 1].intersect(live[b]) != NONE))
      continue;
    rep[b] = a;
    any = true;
    for (u32 w = 0; w < countof(phys[a].w); w++)
      phys[a].w[w] |= phys[b].w[w];
    u64 nb = live[b].n;
    if (nb * nb >= live[a].n) {
      for (u32 i = 0; i < live[b].n; i++)
        live[a].push(live[b][i]);
      live[a].finish();
      continue;
    }
    if (!late[a]) {
      if (moreN == more.n)
        more.add();
      else
        more[moreN].clear();
      late[a] = ++moreN;
    }
    Ranges& m = more[late[a] - 1];
    for (u32 i = 0; i < live[b].n; i++)
      m.push(live[b][i]);
    m.finish();
    if ((u64)m.n * m.n > live[a].n)
      flush(a);
  }
  if (!any)
    return;
  A.walked = false;
  // A marker names a value: once its vreg takes others, it holds where that value is the
  // last one read or written in the block, or lives into it (names: both ends of a copy)
  Vec<u32>&name0 = sc.coalName[0], &name1 = sc.coalName[1], &seen = sc.coalSeen;
  Vec<u8>& web = sc.coalWeb;
  name0.resize(nv);
  name1.resize(nv);
  seen.assign(nv, 0);
  web.assign(nv, 0);
  for (u32 x = 0; x < nv; x++)
    if (rep[x] != x)
      web[find(x)] = 1;
  for (u32 b = 0; b < f.blocks.n; b++) {
    MBlock& mb = f.blocks[b];
    u32 w = 0;
    auto holds = [&](u32 x, u32 r) { return seen[r] == b + 1 ? name0[r] == x || name1[r] == x : A.lv.liveIn(b, x); };
    auto set = [&](u32 r, u32 x, u32 y) {
      seen[r] = b + 1;
      name0[r] = x;
      name1[r] = y;
    };
    for (u32 k = 0; k < mb.insts.n; k++) {
      MInst& m = mb.insts[k];
      bool dbg = m.flags & MF_DBG;
      u32 np = dbg ? dbgPieces(m) : (u32)m.nd + m.nu, cd, cs;
      bool copy = !dbg && T.isCopy(m, cd, cs) && isVreg(cd) && isVreg(cs) && find(cd - VREG0) == find(cs - VREG0);
      for (u32 j = np; j-- > 0;) {
        if (!isVreg(m.r[j]) || (dbg && dbgKind(m, j) != DK_REG))
          continue;
        u32 x = m.r[j] - VREG0, r = find(x);
        m.r[j] = VREG0 + r;
        if (!web[r])
          continue;
        if (dbg && !holds(x, r))
          setDbgKind(m, j, DK_NONE);
        else if (!dbg && (j < m.nd || !holds(x, r)))
          set(r, x, x);
      }
      if (copy) {
        set(find(cd - VREG0), cd - VREG0, cs - VREG0);
        continue;
      }
      if (w != k)
        mb.insts[w] = m;
      w++;
    }
    mb.insts.resize(w);
  }
  // a web lives where one of its vregs does, unless a copy that went was the last to read it
  for (u32 x = 0; x < nv; x++)
    find(x);
  bool exact = true;
  for (u32 k : order)
    exact &= !sc.copies[k].dead || rep[sc.copies[k].x] != rep[sc.copies[k].p - VREG0];
  if (exact)
    f.an.live.rename(rep);
  else
    f.codeChanged();
}

// the values that live into or out of the blocks at marks
static void splitRegion(MFunc& f, Target& T, const Vec<u8>& at) {
  u32 nv = f.nvregs - VREG0;
  u32 nb = f.blocks.n;
  auto within = [&](u32 b) { return at[b] != FA_OUT && at[b] != FA_NONE; };
  u32 callerN[RC_COUNT] = {}, calleeN[RC_COUNT] = {};
  for (u32 c = 0; c < RC_COUNT; c++) {
    const Vec<u32>& ord = f.order[c].n ? f.order[c] : T.ri.order[c];
    for (u32 r : ord)
      if (T.ri.calleeSaved.has(r))
        calleeN[c]++;
      else
        callerN[c]++;
  }
  // referenced without, and live over an edge into or out of the frame
  Vec<u8> refOut, cross;
  refOut.resize(nv);
  cross.resize(nv);
  Vec<u32> uses, defs;
  bool clob = false;
  for (u32 b = 0; b < nb; b++)
    if (!within(b))
      for (const MInst& m : f.blocks[b].insts) {
        if (m.flags & MF_DBG)
          continue;
        uses.clear();
        defs.clear();
        instOperands(T, f, m, uses, defs, clob);
        for (const Vec<u32>* v : {&uses, &defs})
          for (u32 r : *v)
            if (isVreg(r))
              refOut[r - VREG0] = 1;
      }
  const LiveSets& L = vregLiveness(f, T);
  for (u32 b = 0; b < nb; b++) {
    if (frameEnters(at[b]))
      for (u32 k = L.inOff[b]; k < L.inOff[b + 1]; k++)
        cross[L.in[k]] = 1;
    if (frameLeaves(at[b]))
      for (u32 k = L.outOff[b]; k < L.outOff[b + 1]; k++)
        cross[L.out[k]] = 1;
  }
  Vec<u32> cands;
  u32 liveC[RC_COUNT] = {};
  for (u32 x = 0; x < nv; x++) {
    u8 c = f.vclass[x];
    if (!refOut[x] || !cross[x])
      continue;
    liveC[c]++;
    if (calleeN[c] && callerN[c])
      cands.push(x + VREG0);
  }
  for (u32 c = 0; c < RC_COUNT; c++)
    if (liveC[c] && liveC[c] + 2 > callerN[c])
      return;
  // to = from, as a reload that finds its value in a register
  auto copy = [&](u32 to, u32 from, u8 c, MInst& cp) {
    const Vec<u32>& ord = f.order[c].n ? f.order[c] : T.ri.order[c];
    u32 p0 = ord[0], cd, cs;
    cp = T.spillLoad(p0, 0, c);
    if (!T.reloadCopy(p0, p0, cp) || !T.isCopy(cp, cd, cs) || cd != p0 || cs != p0)
      return false;
    cp.r[0] = to;
    for (u32 k = cp.nd; k < (u32)cp.nd + cp.nu; k++)
      if (cp.r[k] == p0)
        cp.r[k] = from;
    return true;
  };
  f.codeChanged();
  Vec<u32> map;
  map.resize(nv);
  for (u32 v : cands) {
    MInst probe;
    if (copy(v, v, f.vclass[v - VREG0], probe)) {
      map[v - VREG0] = cloneVreg(f, v - VREG0);
      rsc.sp.outer.resize(f.nvregs - VREG0);
      rsc.sp.outer[v - VREG0] = 1;
    }
  }
  auto inner = [&](u32 r) { return isVreg(r) && r - VREG0 < nv && map[r - VREG0] ? map[r - VREG0] : r; };
  for (u32 b = 0; b < nb; b++) {
    if (!within(b))
      continue;
    MBlock& B = f.blocks[b];
    for (MInst& m : B.insts) {
      u32 np = m.flags & MF_DBG ? dbgPieces(m) : (u32)m.nd + m.nu;
      for (u32 k = 0; k < np; k++)
        if (!(m.flags & MF_DBG) || dbgKind(m, k) == DK_REG)
          m.r[k] = inner(m.r[k]);
    }
    auto insert = [&](u32 at, const Vec<u32>& live, u32 from, u32 to, bool enter) {
      const MInst* pos = nullptr;
      for (u32 k = enter ? 0 : at; k < B.insts.n && !pos; k++)
        if (!(B.insts[k].flags & MF_DBG) && B.insts[k].line)
          pos = &B.insts[k];
      u32 line = pos ? pos->line : f.line, file = pos ? pos->file : f.file, site = pos ? pos->site : 0;
      for (u32 k = from; k < to; k++) {
        u32 x = live[k];
        if (!map[x])
          continue;
        MInst c;
        copy(enter ? map[x] : x + VREG0, enter ? x + VREG0 : map[x], f.vclass[x], c);
        c.line = line;
        c.file = file;
        c.site = site;
        B.insts.insert(at++, c);
      }
    };
    if (frameEnters(at[b]))
      insert(0, L.in, L.inOff[b], L.inOff[b + 1], true);
    if (frameLeaves(at[b])) {
      u32 j = B.insts.n - 1;
      while (B.insts[j].flags & MF_DBG)
        j--;
      insert(j, L.out, L.outOff[b], L.outOff[b + 1], false);
    }
  }
}

// Values that live on both sides of the frame's blocks (frameBlocks) are
// another vreg within: outside they stay in caller-saved registers
static RIVR_NOINLINE void shrinkWrapSplit(MFunc& f, Target& T) {
  u32 nv = f.nvregs - VREG0;
  if (f.jitCC || f.blocks.n < 2 || !nv || f.hasAlloca)
    return;
  for (const MBlock& B : f.blocks)
    for (const MInst& m : B.insts)
      if (m.op == OP_ASM)
        return;
  Vec<u8> need, at;
  frameNeed(f, T, T.ri.calleeSaved, need, true);
  bool any = false;
  for (u8 x : need)
    any |= x;
  if (need[0] || !any)
    return;
  if (!frameBlocks(f, T, need, at))
    savedBlocks(f, need, at);
  if (at[0] != FA_SAVE)
    splitRegion(f, T, at);
}

struct BaselineScratch {
  Vec<u32> seenBlk;   // NONE, block id, or CROSS
  Vec<u32> useCount;  // occurrence count for hot cross-block selection
  Vec<i32> globalReg;
  Vec<i32> localReg;
  Vec<i32> spill;
  Vec<u8> needStore;
  Vec<u8> zeroBase;
  Vec<u32> uses, defs;
  Vec<MInst> outRev;
  Vec<u32> crossList[RC_COUNT];
  Vec<u32> localSlots[RC_COUNT];
};
static thread_local BaselineScratch bsc;

// Fast O(N_insts) single-pass baseline register allocator for Tier-1 JIT:
// Pass 1 classifies vregs as block-local vs cross-block without iterative CFG liveness.
// Pass 2 assigns top cross-block vregs to dedicated safe global registers, others to stack home slots.
// Pass 3 runs backward block-local allocation + rewriting in a single pass per block.
static RIVR_NOINLINE bool baselineRegalloc(MFunc& f, Target& T, u32 first, SpillStats* stats) {
  const RegInfo& ri = T.ri;
  const u32 nb = f.blocks.n, nv = f.nvregs - VREG0;
  const u32 CROSS = NONE - 1;
  if (f.hasDbg || f.returnsTwice)
    return false;
  if (!nv) {
    if (f.hasSafepoints)
      for (MBlock& b : f.blocks)
        for (MInst& m : b.insts)
          if (m.op == OP_SAFEPOINT)
            m.flags = MF_DBG;
    return true;
  }
  u8 clsUsed[RC_COUNT] = {};
  for (u32 x = 0; x < nv; x++)
    clsUsed[f.vclass[x]] = 1;
  RegSet ordSet[RC_COUNT];
  for (u32 c = 0; c < RC_COUNT; c++) {
    if (!clsUsed[c])
      continue;
    const Vec<u32>& ord = f.order[c].n ? f.order[c] : ri.order[c];
    if (c == RC_X87 || (c == RC_VEC && !T.vecSpills()) || ri.scratch[c][0] == ri.scratch[c][1] || ord.n < 4)
      return false;
    for (u32 r : ord)
      ordSet[c].set(r);
  }

  bsc.seenBlk.assign(nv, NONE);
  bsc.useCount.assign(nv, 0);
  bsc.zeroBase.assign(nv, 0);
  bool hasCall = false;
  RegSet fixedUsed;
  const bool hasBDef = T.hasBranchDef;
  const bool hasEarly = T.hasEarlyDef;
  u32 maxNeed[RC_COUNT] = {};
  auto markPhys = [&](u32 r) {
    if (r < NPHYS)
      fixedUsed.set(r);
  };
  for (u32 b = 0; b < nb; b++) {
    const MBlock& mb = f.blocks[b];
    for (const MInst& m : mb.insts) {
      if (m.op == OP_ASM || (m.pred && isVreg(m.pred)) || (hasBDef && T.branchDef(m)) || (m.flags & MF_DBG))
        return false;
      if (m.op == OP_SAFEPOINT) {
        for (u32 j = 0; j < m.nu; j++)
          if (isVreg(m.r[j])) {
            u32 x = m.r[j] - VREG0;
            bsc.useCount[x]++;
            if (bsc.seenBlk[x] != b)
              bsc.seenBlk[x] = CROSS;
          }
        continue;
      }
      if (m.op == OP_TABLE)
        continue;
      if (m.index && m.shift && !m.imm && !(m.flags & MF_DATA) && isVreg(m.r[m.base]))
        bsc.zeroBase[m.r[m.base] - VREG0] = 1;
      InstOpsView ov = instOperandsView(T, f, m, bsc.uses, bsc.defs);
      hasCall |= ov.clobber;
      if (m.pred)
        markPhys(m.pred);
      u32 uCnt[RC_COUNT] = {}, dCnt[RC_COUNT] = {};
      bool early = hasEarly && T.earlyDef(m);
      // Uses before defs: any upward-exposed use in block b marks the vreg CROSS
      for (u32 j = 0; j < ov.un; j++) {
        u32 u = ov.up[j];
        if (isVreg(u)) {
          u32 x = u - VREG0;
          uCnt[f.vclass[x]]++;
          bsc.useCount[x]++;
          if (bsc.seenBlk[x] != b)
            bsc.seenBlk[x] = CROSS;
        } else {
          markPhys(u);
        }
      }
      for (u32 j = 0; j < ov.dn; j++) {
        u32 d = ov.dp[j];
        if (isVreg(d)) {
          u32 x = d - VREG0;
          dCnt[f.vclass[x]]++;
          bsc.useCount[x]++;
          if (m.pred)
            bsc.seenBlk[x] = CROSS;
          else if (bsc.seenBlk[x] == NONE)
            bsc.seenBlk[x] = b;
          else if (bsc.seenBlk[x] != b)
            bsc.seenBlk[x] = CROSS;
        } else if (!ov.clobber || ri.calleeSaved.has(d)) {
          markPhys(d);
        }
      }
      for (u32 c = 0; c < RC_COUNT; c++) {
        u32 need = early ? (uCnt[c] + dCnt[c]) : std::max(uCnt[c], dCnt[c]);
        if (need > maxNeed[c])
          maxNeed[c] = need;
      }
    }
  }

  // Ensure enough non-fixed registers exist in every used class so pickReg can never exhaust
  if (f.vsub.n)
    return false;
  for (u32 c = 0; c < RC_COUNT; c++) {
    if (!clsUsed[c])
      continue;
    if (maxNeed[c] < 2)
      maxNeed[c] = 2;
    const Vec<u32>& ord = f.order[c].n ? f.order[c] : ri.order[c];
    u32 nonFixed = 0;
    for (u32 r : ord)
      if (!ri.hasAny(fixedUsed, r))
        nonFixed++;
    if (nonFixed < maxNeed[c])
      return false;
  }

  bsc.globalReg.assign(nv, -1);
  bsc.spill.assign(nv, -1);
  for (u32 c = 0; c < RC_COUNT; c++) {
    bsc.crossList[c].clear();
    bsc.localSlots[c].clear();
  }
  for (u32 x = 0; x < nv; x++)
    if (bsc.seenBlk[x] == CROSS)
      bsc.crossList[f.vclass[x]].push(x);

  auto allowed = [&](u32 x, u32 r) -> bool {
    u8 k = x < f.vsub.n ? f.vsub[x] : 0;
    return !k || ri.sub[k - 1].has(r);
  };
  RegSet globalTaken;
  for (u32 c = 0; c < RC_COUNT; c++) {
    Vec<u32>& cl = bsc.crossList[c];
    if (!cl.n)
      continue;
    const Vec<u32>& ord = f.order[c].n ? f.order[c] : ri.order[c];
    u32 reserve = maxNeed[c];
    if (c == RC_FP && clsUsed[RC_VEC])
      reserve = std::max(reserve, maxNeed[RC_VEC]);
    if (c == RC_VEC && clsUsed[RC_FP])
      reserve = std::max(reserve, maxNeed[RC_FP]);
    u32 pool[NPHYS], npool = 0, nonFixedAvail = 0;
    for (u32 r : ord)
      if (!ri.hasAny(fixedUsed, r) && !ri.hasAny(globalTaken, r))
        nonFixedAvail++;
    u32 maxGlob = nonFixedAvail > reserve ? nonFixedAvail - reserve : 0;
    if (hasCall) {
      for (u32 r : ord) {
        if (npool >= maxGlob)
          break;
        if (!ri.calleeSaved.has(r) || (c == RC_VEC && ri.vecClobbered.has(r)))
          continue;
        if (ri.hasAny(fixedUsed, r) || ri.hasAny(globalTaken, r))
          continue;
        bool ok = true;
        for (u32 a : ri.alias[r])
          if (!ri.calleeSaved.has(a))
            ok = false;
        if (ok)
          pool[npool++] = r;
      }
    } else {
      for (u32 pass = 0; pass < 2 && npool < maxGlob; pass++)
        for (u32 r : ord) {
          if (npool >= maxGlob)
            break;
          bool cs = ri.calleeSaved.has(r);
          if ((pass == 0) == cs)
            continue;
          if (ri.hasAny(fixedUsed, r) || ri.hasAny(globalTaken, r))
            continue;
          pool[npool++] = r;
        }
    }
    u32 take = cl.n < npool ? cl.n : npool;
    if (cl.n > take && take > 0) {
      for (u32 i = 0; i < take; i++) {
        u32 best = i;
        for (u32 j = i + 1; j < cl.n; j++)
          if (bsc.useCount[cl[j]] > bsc.useCount[cl[best]])
            best = j;
        if (best != i)
          std::swap(cl[i], cl[best]);
      }
    }
    for (u32 i = 0; i < cl.n; i++) {
      u32 x = cl[i];
      i32 pick = -1;
      if (i < npool) {
        for (u32 pass = 0; pass < 2 && pick < 0; pass++)
          for (u32 p = 0; p < npool; p++) {
            u32 r = pool[p];
            if (ri.hasAny(globalTaken, r) || !allowed(x, r))
              continue;
            if (pass == 0 && bsc.zeroBase[x] && ri.needsDisp.has(r))
              continue;
            pick = (i32)r;
            break;
          }
      }
      if (pick >= 0) {
        bsc.globalReg[x] = pick;
        globalTaken.set((u32)pick);
        f.usedRegs.set((u32)pick);
      } else {
        bsc.spill[x] = (i32)allocSpillSlot(f, T, (u8)c);
      }
    }
  }

  bsc.localReg.assign(nv, -1);
  bsc.needStore.assign(nv, 0);
  u32 regOwner[NPHYS];
  for (u32 r = 0; r < NPHYS; r++)
    regOwner[r] = NONE;
  u32 activeList[NPHYS];

  for (u32 b = 0; b < nb; b++) {
    MBlock& mb = f.blocks[b];
    if (!mb.insts.n)
      continue;
    bsc.outRev.clear();
    bsc.outRev.reserve(mb.insts.n + 8);
    Vec<MInst>& outRev = bsc.outRev;
    RegSet busyRegs = globalTaken;
    RegSet physLive;
    u32 activeN = 0;
    u32 localSlotUsed[RC_COUNT] = {};

    auto ensureSlot = [&](u32 x) -> u32 {
      if (bsc.spill[x] >= 0)
        return (u32)bsc.spill[x];
      u8 c = f.vclass[x];
      if (localSlotUsed[c] == bsc.localSlots[c].n)
        bsc.localSlots[c].push(allocSpillSlot(f, T, c));
      u32 s = bsc.localSlots[c][localSlotUsed[c]++];
      bsc.spill[x] = (i32)s;
      return s;
    };
    auto bindLocal = [&](u32 x, u32 r) {
      bsc.localReg[x] = (i32)r;
      regOwner[r] = x;
      busyRegs.set(r);
      activeList[activeN++] = r;
      f.usedRegs.set(r);
    };
    auto unbindLocal = [&](u32 r) {
      u32 x = regOwner[r];
      if (x == NONE)
        return;
      bsc.localReg[x] = -1;
      regOwner[r] = NONE;
      busyRegs.clr(r);
      for (u32 k = 0; k < activeN; k++)
        if (activeList[k] == r) {
          activeList[k] = activeList[--activeN];
          break;
        }
    };
    auto evictOne = [&](u32 q, const MInst& at) {
      u32 y = regOwner[q];
      if (y == NONE)
        return;
      u32 s = ensureSlot(y);
      emitAccess(outRev, f, T, true, q, s, at, f.vclass[y]);
      bsc.needStore[y] = 1;
      unbindLocal(q);
    };
    auto evictOverlapping = [&](u32 r, const MInst& at) {
      evictOne(r, at);
      for (u32 a : ri.alias[r])
        evictOne(a, at);
    };
    auto hasAnyFast = [&](const RegSet& s, u32 r) -> bool {
      if (s.hasFast(r))
        return true;
      if (ri.alias[r].n)
        for (u32 a : ri.alias[r])
          if (s.hasFast(a))
            return true;
      return false;
    };
    auto pickReg = [&](u32 x, const RegSet& avoid, i32 hint, const MInst& at) -> u32 {
      u8 c = f.vclass[x];
      RegSet blocked;
      for (u32 w = 0; w < countof(blocked.w); w++)
        blocked.w[w] = busyRegs.w[w] | physLive.w[w] | avoid.w[w];
      if (hint >= 0 && ordSet[c].hasFast((u32)hint) && !hasAnyFast(blocked, (u32)hint) && allowed(x, (u32)hint))
        return (u32)hint;
      const Vec<u32>& ord = f.order[c].n ? f.order[c] : ri.order[c];
      i32 fbDisp = -1, fbCallee = -1;
      for (u32 r : ord) {
        if (hasAnyFast(blocked, r) || !allowed(x, r))
          continue;
        bool badDisp = bsc.zeroBase[x] && ri.needsDisp.hasFast(r);
        bool isCS = ri.calleeSaved.hasFast(r);
        if (!badDisp && !isCS)
          return r;
        if (!badDisp && fbCallee < 0)
          fbCallee = (i32)r;
        else if (fbDisp < 0)
          fbDisp = (i32)r;
      }
      if (fbCallee >= 0)
        return (u32)fbCallee;
      if (fbDisp >= 0)
        return (u32)fbDisp;
      RegSet hard;
      for (u32 w = 0; w < countof(hard.w); w++)
        hard.w[w] = globalTaken.w[w] | physLive.w[w] | avoid.w[w];
      for (u32 k = 0; k < activeN; k++) {
        u32 r = activeList[k];
        if (ri.cls[r] != c || hasAnyFast(hard, r) || !allowed(x, r))
          continue;
        evictOverlapping(r, at);
        if (!hasAnyFast(busyRegs, r))
          return r;
      }
      for (u32 r : ord) {
        if (hasAnyFast(hard, r) || !allowed(x, r))
          continue;
        evictOverlapping(r, at);
        if (!hasAnyFast(busyRegs, r))
          return r;
      }
      fatal("internal: baseline regalloc exhausted class %u", c);
    };

    for (u32 i = mb.insts.n; i-- > 0;) {
      MInst m = mb.insts[i];
      const MInst orig = m;
      if (m.op == OP_TABLE) {
        outRev.pushFast(m);
        continue;
      }
      if (m.op == OP_SAFEPOINT) {
        for (u32 j = m.nu; j-- > 0;) {
          if (!isVreg(m.r[j]))
            continue;
          u32 x = m.r[j] - VREG0;
          if (bsc.globalReg[x] >= 0) {
            m.r[j] = (u32)bsc.globalReg[x];
          } else {
            u32 s = ensureSlot(x);
            if (bsc.localReg[x] >= 0) {
              u32 r = (u32)bsc.localReg[x];
              emitAccess(outRev, f, T, true, r, s, orig, f.vclass[x]);
              unbindLocal(r);
            }
            bsc.needStore[x] = 1;
            safepointSlot(m, j, s);
          }
        }
        m.flags = MF_DBG;
        outRev.pushFast(m);
        continue;
      }

      InstOpsView ov = instOperandsView(T, f, m, bsc.uses, bsc.defs);
      bool early = hasEarly && T.earlyDef(m);
      u32 cd = 0, cs = 0;
      bool isCp = !(m.flags & (MF_VOL | MF_SIDE)) && !m.pred && m.nd == 1 &&
                  (m.nu == 1 || (m.nu == 2 && m.r[1] == m.r[2])) && T.isCopy(m, cd, cs);
      if (isCp && isVreg(cd)) {
        u32 dx = cd - VREG0;
        if (bsc.seenBlk[dx] == b && bsc.localReg[dx] < 0 && !bsc.needStore[dx])
          continue;
      }

      RegSet useFixed, defFixed;
      if (m.pred)
        useFixed.set(m.pred);
      for (u32 j = 0; j < ov.un; j++)
        if (!isVreg(ov.up[j]))
          useFixed.set(ov.up[j]);
      if (!ov.clobber)
        for (u32 j = 0; j < ov.dn; j++)
          if (!isVreg(ov.dp[j]))
            defFixed.set(ov.dp[j]);

      // Step 3B: handle call clobbers & defs
      if (ov.clobber) {
        for (u32 k = activeN; k-- > 0;) {
          u32 r = activeList[k], y = regOwner[r];
          bool clob = !f.callPreserved.has(r) &&
                      (!ri.calleeSaved.has(r) || (f.vclass[y] == RC_VEC && ri.vecClobbered.has(r)));
          for (u32 a : ri.alias[r])
            if (!f.callPreserved.has(a) && !ri.calleeSaved.has(a))
              clob = true;
          if (clob)
            evictOne(r, orig);
        }
        for (u32 w = 0; w < countof(physLive.w); w++)
          physLive.w[w] &= (ri.calleeSaved.w[w] | f.callPreserved.w[w]);
      } else {
        for (u32 j = 0; j < ov.dn; j++)
          if (!isVreg(ov.dp[j])) {
            u32 d = ov.dp[j];
            evictOverlapping(d, orig);
            physLive.clr(d);
            for (u32 a : ri.alias[d])
              physLive.clr(a);
          }
      }

      RegSet defReserved = defFixed;
      u32 freeAfterDefs[MI_OPS], nFreeDefs = 0;
      i32 copyDstReg = isCp && !isVreg(cd) ? (i32)cd : -1;
      for (u32 j = 0; j < m.nd; j++) {
        if (!isVreg(m.r[j])) {
          defReserved.set(m.r[j]);
          continue;
        }
        u32 vr = orig.r[j], x = vr - VREG0;
        bool defAndUse = false;
        for (u32 q = m.nd; q < (u32)m.nd + m.nu; q++)
          if (orig.r[q] == vr) {
            defAndUse = true;
            break;
          }
        u32 defReg = 0;
        if (bsc.globalReg[x] >= 0) {
          defReg = (u32)bsc.globalReg[x];
        } else if (bsc.localReg[x] >= 0) {
          u32 lr = (u32)bsc.localReg[x];
          if (((defAndUse || early) && ri.hasAny(useFixed, lr)) || ri.hasAny(defReserved, lr)) {
            evictOne(lr, orig);
            RegSet avoid = defReserved;
            if (defAndUse || early)
              for (u32 w = 0; w < countof(avoid.w); w++)
                avoid.w[w] |= useFixed.w[w];
            defReg = pickReg(x, avoid, -1, orig);
            f.usedRegs.set(defReg);
            if (defAndUse)
              bindLocal(x, defReg);
          } else {
            defReg = lr;
            if (!defAndUse)
              freeAfterDefs[nFreeDefs++] = lr;
          }
        } else {
          RegSet avoid = defReserved;
          if (defAndUse || early)
            for (u32 w = 0; w < countof(avoid.w); w++)
              avoid.w[w] |= useFixed.w[w];
          i32 hint = (isCp && !defAndUse && !early && !isVreg(cs)) ? (i32)cs : -1;
          defReg = pickReg(x, avoid, hint, orig);
          f.usedRegs.set(defReg);
          if (defAndUse)
            bindLocal(x, defReg);
        }
        m.r[j] = defReg;
        defReserved.set(defReg);
        if (isCp && j == 0)
          copyDstReg = (i32)defReg;
        if (bsc.globalReg[x] < 0 && (bsc.seenBlk[x] == CROSS || bsc.needStore[x])) {
          u32 s = ensureSlot(x);
          emitAccess(outRev, f, T, false, defReg, s, orig, f.vclass[x]);
          bsc.needStore[x] = 0;
        }
      }
      for (u32 k = 0; k < nFreeDefs; k++)
        unbindLocal(freeAfterDefs[k]);

      // Step 3C: handle physical and vreg uses
      for (u32 j = 0; j < ov.un; j++)
        if (!isVreg(ov.up[j])) {
          evictOverlapping(ov.up[j], orig);
          physLive.set(ov.up[j]);
        }
      if (m.pred) {
        evictOverlapping(m.pred, orig);
        physLive.set(m.pred);
      }
      RegSet useReserved = useFixed;
      if (early)
        for (u32 w = 0; w < countof(useReserved.w); w++)
          useReserved.w[w] |= defReserved.w[w];
      for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++)
        if (isVreg(orig.r[j])) {
          u32 x = orig.r[j] - VREG0;
          if (bsc.globalReg[x] >= 0)
            useReserved.set((u32)bsc.globalReg[x]);
          else if (bsc.localReg[x] >= 0)
            useReserved.set((u32)bsc.localReg[x]);
        }
      for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++) {
        u32 vr = orig.r[j];
        if (!isVreg(vr))
          continue;
        bool reused = false;
        for (u32 q = 0; q < j; q++)
          if (orig.r[q] == vr) {
            m.r[j] = m.r[q];
            reused = true;
            break;
          }
        if (reused)
          continue;
        u32 x = vr - VREG0;
        if (bsc.globalReg[x] >= 0) {
          m.r[j] = (u32)bsc.globalReg[x];
          useReserved.set(m.r[j]);
          continue;
        }
        if (bsc.localReg[x] >= 0) {
          u32 lr = (u32)bsc.localReg[x];
          if (early && ri.hasAny(defReserved, lr)) {
            evictOne(lr, orig);
            u32 nr = pickReg(x, useReserved, -1, orig);
            bindLocal(x, nr);
            m.r[j] = nr;
            useReserved.set(nr);
          } else {
            m.r[j] = lr;
            useReserved.set(lr);
          }
          continue;
        }
        i32 hint = (isCp && copyDstReg >= 0) ? copyDstReg : -1;
        u32 nr = pickReg(x, useReserved, hint, orig);
        bindLocal(x, nr);
        m.r[j] = nr;
        useReserved.set(nr);
      }

      // Step 3D: emit rewritten instruction (skipping self-copies)
      u32 fd, fs;
      if (!(isCp && T.isCopy(m, fd, fs) && fd == fs))
        outRev.pushFast(m);
    }

    // Step 3F: reload cross-block home-slot vregs live at block entry
    MInst ref = mb.insts[0];
    for (u32 k = activeN; k-- > 0;) {
      u32 r = activeList[k], x = regOwner[r];
      u32 s = ensureSlot(x);
      emitAccess(outRev, f, T, true, r, s, ref, f.vclass[x]);
      bsc.localReg[x] = -1;
      bsc.needStore[x] = 0;
      regOwner[r] = NONE;
    }
    mb.insts.resize(outRev.n);
    for (u32 k = 0; k < outRev.n; k++)
      mb.insts[k] = outRev[outRev.n - 1 - k];
  }

  f.codeChanged();
  if (stats && first < f.slots.n)
    for (const MBlock& b : f.blocks)
      for (const MInst& m : b.insts) {
        if (slotOf(f, m, first) < 0)
          continue;
        if (spillStoreReg(m) >= 0)
          stats->stores++;
        else if (isSpillLoad(m))
          stats->loads++;
        else
          stats->folded++;
      }
  if (nv > 8192) {
    trimVec(bsc.seenBlk, 32768);
    trimVec(bsc.useCount, 32768);
    trimVec(bsc.globalReg, 32768);
    trimVec(bsc.localReg, 32768);
    trimVec(bsc.spill, 32768);
    trimVec(bsc.needStore, 32768);
    trimVec(bsc.zeroBase, 32768);
    trimVec(bsc.outRev, 65536);
  }
  return true;
}

u32 regalloc(MFunc& f, Target& T, SpillStats* stats) {
  if (f.baseline) {
    u32 first = f.slots.n;
    if (baselineRegalloc(f, T, first, stats))
      return first;
  }
  rsc.sp.outer.clear();
  Split& sp = rsc.sp;
  sp.temp.assign(f.nvregs - VREG0, 0);
  sp.rounds = 0;
  Allocator A(f, T, sp, asc, fixedReg, fixedNoCallReg, callRanges, nonSplitCallRanges, prevAllocSet);
  if (f.level && !f.returnsTwice)
    coalesceCopies(A);
  if (f.level)
    shrinkWrapSplit(f, T);
  sp.home.assign(f.nvregs - VREG0, -1);
  sp.temp.assign(f.nvregs - VREG0, 0);
  sp.isHome.clear();
  sp.within.clear();
  for (u32 c = 0; c < RC_COUNT; c++)
    sp.noTemps[c] = f.baseline ? 1 : 0;
  // slots from here on are spill slots
  u32 first = f.slots.n;
  u32 rounds = 0;
  while (!allocate(A)) {
    if (++rounds >= 64) {
      for (u32 c = 0; c < RC_COUNT; c++)
        sp.noTemps[c] = 1;
      if (rounds >= 128)
        fatal("regalloc did not converge");
    }
  }
  if (f.level && !f.returnsTwice)
    coalesceSlots(f, T, first);
  if (f.level)
    cleanSpills(f, T, first);
  redundantCopies(f, T);
  // from here on markers
  if (f.hasSafepoints)
    for (MBlock& b : f.blocks)
      for (MInst& m : b.insts)
        if (m.op == OP_SAFEPOINT)
          m.flags = MF_DBG;
  if (stats && first < f.slots.n)
    for (const MBlock& b : f.blocks)
      for (const MInst& m : b.insts) {
        if (slotOf(f, m, first) < 0)
          continue;
        if (spillStoreReg(m) >= 0)
          stats->stores++;
        else if (isSpillLoad(m))
          stats->loads++;
        else
          stats->folded++;
      }
  if (f.nvregs - VREG0 > 8192)
    trimRegallocScratch();
  return first;
}
