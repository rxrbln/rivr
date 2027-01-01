// rivr - merging of equal block tails
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/target.h"

// Cross-jumping (Wulf, Johnsson, Weinstock, Hobbs and Geschke, "The Design of
// an Optimizing Compiler", 1975) after register allocation: blocks that end
// with the same instructions keep one copy of them, the others jump to it.
// The blocks sorted by their instructions from the last one backwards are the
// leaves of the trie of their tails; its inner nodes, from the deepest up,
// are the tails to merge. Merged successors make further tails equal: rounds
// over the changed blocks and those with the same last jump, until nothing
// changes. Every transfer is explicit here, and calls covered
// by different landing pads or actions differ. Frequent blocks at a table
// jump are not merged (replicated dispatch: Ertl and Gregg, "Optimizing
// indirect branch prediction accuracy in virtual machine interpreters", PLDI
// 2003): each handler of an interpreter keeps its own fetch and table jump.
namespace {
const u32 NONE = ~0u;
constexpr u32 MIN_TAIL = 4;       // the shortest tail worth a jump
constexpr u32 MIN_TAIL_SIZE = 3;  // for -Os, -Oz

struct Tails {
  MFunc& f;
  Target& T;
  Vec<double> freq;  // each block's estimated frequency
  double entry = 0;
  MInst jump;  // an unconditional jump
  bool haveJump = false;
  Vec<Vec<u32>> from;  // by block: its predecessors, also former ones
  Vec<i32> dest;       // by block of only a jump: its target, -1 others
  Vec<u32> changed;    // the blocks a round changed

  Tails(MFunc& f, Target& T) : f(f), T(T) {}

  // to its symbol's block: a jump through a table names the table
  bool jumps(const MInst& m) const {
    return !(m.flags & MF_PATCH) && blockJump(T, m) && !(f.blocks[m.sym].insts.n && f.blocks[m.sym].insts[0].op == OP_TABLE);
  }
  static bool real(const MInst& m) { return !(m.flags & MF_DBG) || m.op == OP_SAFEPOINT; }
  static u32 realCount(const MBlock& b) {
    u32 n = 0;
    for (const MInst& m : b.insts)
      n += real(m);
    return n;
  }
  // the real instruction before index k, -1: none
  static i32 before(const MBlock& b, i32 k) {
    while (--k >= 0 && !real(b.insts[(u32)k])) {
    }
    return k;
  }
  // the same, -1 also at an instruction that belongs to its place
  i32 prev(const MBlock& b, i32 k) const {
    k = before(b, k);
    if (k < 0)
      return k;
    const MInst& m = b.insts[(u32)k];
    return m.op == OP_ASM || m.op == OP_TABLE || m.op == OP_SAFEPOINT || m.cfi || m.ds || T.onePlace(m) ? -1 : k;
  }

  // a total order of instructions, 0: the same but for the source position
  i32 order(const MInst& a, const MInst& b) const {
    auto cmp = [](auto x, auto y) { return x < y ? -1 : x > y ? 1
                                                              : 0; };
    i32 c = cmp(a.op, b.op);
    if (!c)
      c = cmp(a.sym, b.sym);
    if (!c)
      c = cmp(a.imm, b.imm);
    if (!c)
      c = cmp(a.coff, b.coff);
    if (!c)
      c = cmp(a.aux, b.aux);
    if (!c)
      c = cmp(a.flags, b.flags);
    if (!c)
      c = cmp(a.nd << 8 | a.nu, b.nd << 8 | b.nu);
    if (!c)
      c = cmp(a.base << 16 | a.index << 8 | a.shift, b.base << 16 | b.index << 8 | b.shift);
    if (!c)
      c = cmp(a.pred << 8 | a.msize, b.pred << 8 | b.msize);
    for (u32 k = 0; k < (u32)a.nd + a.nu && !c; k++)
      c = cmp(a.r[k], b.r[k]);
    // calls of JIT code keep theirs, the stacks of errors show it
    if (!c && f.keepPlaces && (a.line != b.line || a.site != b.site)) {
      Vec<u32> uses, defs;
      bool clobber = false;
      instOperands(T, f, a, uses, defs, clobber);
      if (clobber)
        c = cmp((u64)a.line << 16 | a.site, (u64)b.line << 16 | b.site);
    }
    return c;
  }

  // the order of two blocks from their ends; n: their common tail's length
  i32 order(u32 a, u32 b, u32& n) const {
    const MBlock &A = f.blocks[a], &B = f.blocks[b];
    n = 0;
    if (A.ehPad != B.ehPad)
      return A.ehPad < B.ehPad ? -1 : 1;
    if (A.ehAction != B.ehAction)
      return A.ehAction < B.ehAction ? -1 : 1;
    for (i32 i = (i32)A.insts.n, j = (i32)B.insts.n;; n++) {
      i = prev(A, i);
      j = prev(B, j);
      if (i < 0 || j < 0)
        return i < 0 && j < 0 ? (a < b ? -1 : a > b) : i < 0 ? -1
                                                             : 1;
      if (i32 c = order(A.insts[(u32)i], B.insts[(u32)j]))
        return c;
    }
  }

  // the index of the n-th real instruction from the end
  static u32 cutAt(const MBlock& b, u32 n) {
    i32 k = (i32)b.insts.n;
    while (n--)
      k = before(b, k);
    return (u32)k;
  }

  // the longest tail of at most n instructions of b that reads no condition
  // flags or other implicit state from before it, nor a register a jump to it may overwrite
  u32 validCut(const MBlock& b, u32 n) {
    Vec<u32> uses, defs, live;
    SchedInfo si;
    bool unknown = false, far = false;
    u32 best = 0;
    i32 k = (i32)b.insts.n;
    for (u32 c = 1; c <= n; c++) {
      k = before(b, k);
      const MInst& m = b.insts[(u32)k];
      if (m.flags & (MF_PATCH | MF_TRAP))
        break;
      bool clobber = false;
      uses.clear();
      defs.clear();
      si.reset();
      T.operands(m, uses, defs, clobber);
      T.schedInfo(m, si);
      if (clobber) {
        live.clear();
        unknown = false;
      } else {
        // an instruction the target does not describe may read any
        bool res = false;
        for (u32 x : si.uses)
          res |= x >= RES0;
        for (u32 x : si.defs)
          res |= x >= RES0;
        unknown |= c > 1 && si.cls == OC_NONE && !res && !(jumps(m) && m.nu);
        for (u32 d : si.defs)
          for (u32 q = 0; q < live.n;)
            if (live[q] == d) {
              live[q] = live.back();
              live.pop();
            } else
              q++;
        for (u32 u : si.uses)
          if (u >= RES0)
            live.push(u);
      }
      for (u32 d : defs)
        far &= d != T.farJump;
      for (u32 u : uses)
        far |= u == T.farJump;
      if (!unknown && !live.n && !far)
        best = c;
    }
    return best;
  }

  // the last instruction leaves or its jumps are all of the block's transfers
  bool explicitEnd(const MBlock& b) {
    i32 k = prev(b, (i32)b.insts.n);
    return k >= 0 && (jumps(b.insts[(u32)k]) || !b.succs.n || (b.succs.n == 1 && (i32)b.succs[0] == b.ehPad));
  }

  void addEdge(u32 at, u32 s, double w, bool known) {
    from[s].push(at);
    addEdge(f.blocks[at], s, w, known);
  }
  static void addEdge(MBlock& b, u32 s, double w, bool known) {
    for (u32 k = 0; k < b.succs.n; k++)
      if (b.succs[k] == s) {
        if (known && b.weight.n)
          b.weight[k] += w;
        return;
      }
    b.succs.push(s);
    if (known)
      b.weight.push(w);
  }

  // branches and the jump after them to the same block: the jump alone
  void sameTwice(MBlock& B) {
    i32 e = before(B, (i32)B.insts.n), c;
    while (e >= 0 && (c = before(B, e)) >= 0 && jumps(B.insts[(u32)e]) && jumps(B.insts[(u32)c]) && !B.insts[(u32)c].nd &&
           !(B.insts[(u32)c].flags & MF_SIDE) && B.insts[(u32)c].sym == B.insts[(u32)e].sym) {
      B.insts.erase((u32)c);
      e--;
    }
  }

  // b's insts from at on are gone: its successors by the jumps left, to s as well
  void retarget(u32 block, u32 at, u32 s, double w, u32 tail) {
    MBlock& b = f.blocks[block];
    bool known = b.weight.n == b.succs.n;
    auto jumpsTo = [&](u32 from, u32 to, u32 x) {
      for (u32 k = from; k < to; k++)
        if (real(b.insts[k]) && jumps(b.insts[k]) && b.insts[k].sym == x)
          return true;
      return false;
    };
    MBlock old;
    old.succs = std::move(b.succs);
    old.weight = std::move(b.weight);
    for (u32 k = 0; k < old.succs.n; k++) {
      u32 x = old.succs[k];
      double wx = known ? old.weight[k] : 0;
      bool pad = (i32)x == b.ehPad, head = pad || jumpsTo(0, at, x), in = pad || jumpsTo(at, b.insts.n, x);
      if (head && in)
        wx /= 2;
      if (head)
        addEdge(block, x, wx, known);
      if (in)
        addEdge(tail, x, wx, known);
    }
    addEdge(block, s, w, known);
  }

  // the debug markers of the merged tail: the variables' places if all blocks
  // agree, else unknown
  void markers(const Vec<u32>& run, u32 n, u32 t) {
    auto same = [&](const MBlock& A, const MBlock& B) {
      u32 i = cutAt(A, n), j = cutAt(B, n);
      for (; i < A.insts.n && j < B.insts.n; i++, j++) {
        const MInst &a = A.insts[i], &b = B.insts[j];
        if (real(a) != real(b) || (!real(a) && (order(a, b) || a.r[0] != b.r[0] || a.r[1] != b.r[1])))
          return false;
      }
      return i == A.insts.n && j == B.insts.n;
    };
    bool eq = true;
    for (u32 b : run)
      eq &= same(f.blocks[run[0]], f.blocks[b]);
    if (eq)
      return;
    Vec<MInst> out;
    for (u32 b : run) {
      const MBlock& B = f.blocks[b];
      for (u32 k = cutAt(B, n); k < B.insts.n; k++)
        if (!real(B.insts[k])) {
          MInst m;
          m.op = OP_DBG;
          m.flags = MF_DBG;
          m.sym = B.insts[k].sym;
          m.line = B.insts[k].line;
          m.file = B.insts[k].file;
          m.site = B.insts[k].site;
          out.push(m);
        }
    }
    for (const MInst& m : f.blocks[t].insts)
      if (real(m))
        out.push(m);
    f.blocks[t].insts = std::move(out);
  }

  // a reference to a jump table: the block jumps through it
  bool viaTable(u32 b) const {
    for (const MInst& m : f.blocks[b].insts)
      if (real(m) && m.op != OP_TABLE && m.op != OP_ASM && T.symKind(m.op) == SYM_BLOCK && f.blocks[m.sym].insts.n &&
          f.blocks[m.sym].insts[0].op == OP_TABLE)
        return true;
    return false;
  }

  // Whole block b, equal to block to, that jumps through a table or to the block that does stays for its
  // most frequent predecessor, one running more often than the function is entered; the others go to block to.
  bool keepFor(u32 b, u32 to, bool& moved) {
    const MBlock& B = f.blocks[b];
    i32 e = before(B, (i32)B.insts.n);
    if (f.size || !(viaTable(b) || (e >= 0 && B.succs.n == 1 && jumps(B.insts[(u32)e]) && viaTable(B.insts[(u32)e].sym))))
      return false;
    i32 hot = -1;
    double w = entry;
    for (u32 p : from[b]) {
      const MBlock& P = f.blocks[p];
      for (u32 k = 0; k < P.succs.n && P.weight.n == P.succs.n && p != b; k++)
        if (P.succs[k] == b && P.weight[k] > w) {
          hot = (i32)p;
          w = P.weight[k];
        }
    }
    if (hot < 0)
      return false;
    // the others by their jumps; one that reaches b through a table keeps it
    for (u32 p : from[b]) {
      MBlock& P = f.blocks[p];
      bool known = P.weight.n == P.succs.n, by = false;
      if ((i32)p == hot || p == b || (i32)b == P.ehPad || viaTable(p))
        continue;
      for (MInst& m : P.insts)
        if (real(m) && jumps(m) && m.sym == b) {
          m.sym = to;
          by = true;
        }
      for (u32 k = 0; by && k < P.succs.n; k++) {
        if (P.succs[k] != b)
          continue;
        double pw = known ? P.weight[k] : 0;
        P.succs.erase(k);
        if (known)
          P.weight.erase(k);
        addEdge(p, to, pw, known);
        sameTwice(P);
        freq[to] += pw;
        freq[b] = freq[b] > pw ? freq[b] - pw : 0;
        changed.push(p);
        moved = true;
        break;
      }
    }
    return true;
  }

  // one copy of the last n instructions of the blocks of run (shorter where
  // the cut needs it): its block and length, false: nothing to gain
  bool merge(Vec<u32>& run, u32& n, u32& to) {
    auto whole = [&](u32 b) { return b && !f.blocks[b].isEhPad && realCount(f.blocks[b]) == n; };
    bool allWhole = true;
    for (u32 b : run)
      allWhole &= whole(b);
    if (!allWhole)
      n = validCut(f.blocks[run[0]], n);
    if (!n)
      return false;
    u32 k = 0;
    i32 t = -1;
    for (u32 b : run) {
      bool w = whole(b);
      if (!w && (n < (f.size ? MIN_TAIL_SIZE : MIN_TAIL) || (!f.size && freq[b] > entry)))
        continue;
      if (w && t < 0)
        t = (i32)b;
      run[k++] = b;
    }
    run.resize(k);
    if (k < 2)
      return false;
    const MBlock& R = f.blocks[run[0]];
    MInst j = R.insts[(u32)before(R, (i32)R.insts.n)];
    if (!jumps(j)) {
      if (!haveJump)
        return false;
      j = jump;
    }
    if (t < 0) {
      MBlock N = R.covered();
      for (u32 q = cutAt(R, n); q < R.insts.n; q++)
        N.insts.push(R.insts[q]);
      t = (i32)f.blocks.n;
      f.blocks.push(std::move(N));
      freq.push(0.0);
      from.add();
      dest.push(-1);
    }
    to = (u32)t;
    j.sym = to;
    bool moved = false;
    k = 0;
    for (u32 b : run)
      if (b == to || !whole(b) || !keepFor(b, to, moved))
        run[k++] = b;
    run.resize(k);
    if (k < 2) {
      if (moved)
        changed.push(to);
      return moved;
    }
    markers(run, n, to);
    for (u32 b : run) {
      changed.push(b);
      if (b == to)
        continue;
      MBlock& B = f.blocks[b];
      u32 at = cutAt(B, n);
      const MInst& first = B.insts[at];
      j.line = first.line;
      j.file = first.file;
      j.site = first.site;
      retarget(b, at, to, freq[b], to);
      freq[to] += freq[b];
      B.insts.resize(at);
      B.insts.push(j);
    }
    changed.push(to);
    if (f.blocks[to].weight.n != f.blocks[to].succs.n)
      f.blocks[to].weight.clear();
    return true;
  }

  static void unique(Vec<u32>& v) {
    msort(v, [](u32 a, u32 b) { return a < b; });
    u32 n = 0;
    for (u32 x : v)
      if (!n || v[n - 1] != x)
        v[n++] = x;
    v.resize(n);
  }

  // jumps to changed blocks of only a jump go to its target, landing pads as well
  void forward() {
    u32 nb = f.blocks.n;
    Vec<u32> preds;
    unique(changed);
    for (u32 b : changed) {
      const MBlock& B = f.blocks[b];
      i32 k = before(B, (i32)B.insts.n);
      if (b && k >= 0 && before(B, k) < 0 && jumps(B.insts[(u32)k]) && B.insts[(u32)k].sym != b) {
        dest[b] = (i32)B.insts[(u32)k].sym;
        for (u32 p : from[b])
          preds.push(p);
      }
    }
    unique(preds);
    auto last = [&](u32 s) {
      for (u32 k = 0; k < nb && dest[s] >= 0; k++)
        s = (u32)dest[s];
      return s;
    };
    for (u32 b : preds) {
      MBlock& B = f.blocks[b];
      if (B.ehPad >= 0 && dest[(u32)B.ehPad] >= 0) {
        u32 pad = last((u32)B.ehPad);
        for (u32& x : B.succs)
          if ((i32)x == B.ehPad)
            x = pad;
        B.ehPad = (i32)pad;
        from[pad].push(b);
        changed.push(b);
        f.blocks[pad].isEhPad = true;
      }
    }
    for (u32 b : preds) {
      MBlock& B = f.blocks[b];
      i32 e = before(B, (i32)B.insts.n);
      if (e < 0 || !jumps(B.insts[(u32)e]))
        continue;
      bool any = false;
      for (u32 s : B.succs)
        any |= dest[s] >= 0;
      if (!any)
        continue;
      changed.push(b);
      for (MInst& m : B.insts)
        if (real(m) && jumps(m))
          m.sym = last(m.sym);
      bool known = B.weight.n == B.succs.n;
      Vec<u32> ss = std::move(B.succs);
      Vec<double> ws = std::move(B.weight);
      B.succs.clear();
      B.weight.clear();
      for (u32 k = 0; k < ss.n; k++) {
        double w = known ? ws[k] : 0;
        u32 s = (i32)ss[k] == B.ehPad ? ss[k] : last(ss[k]);
        for (u32 x = ss[k]; x != s; x = (u32)dest[x])
          if (f.blocks[x].weight.n)
            f.blocks[x].weight[0] = f.blocks[x].weight[0] > w ? f.blocks[x].weight[0] - w : 0;
        addEdge(b, s, w, known);
      }
      sameTwice(B);
    }
  }

  bool candidate(u32 b) {
    const MBlock& B = f.blocks[b];
    i32 k = prev(B, (i32)B.insts.n);
    return k >= 0 && (before(B, k) >= 0 || !jumps(B.insts[(u32)k])) && explicitEnd(B);
  }
  // the block candidate b's last instruction jumps to, NONE without a jump
  u32 lastTarget(u32 b) {
    const MBlock& B = f.blocks[b];
    const MInst& m = B.insts[(u32)before(B, (i32)B.insts.n)];
    return jumps(m) ? m.sym : NONE;
  }

  // the candidates that may share a tail with a changed one
  void related(Vec<u32>& cand) {
    Vec<u32> to;
    for (u32 b : changed)
      if (candidate(b))
        to.push(lastTarget(b));
    unique(to);
    cand.clear();
    for (u32 s : to) {
      u32 n = s == NONE ? f.blocks.n : from[s].n;
      for (u32 k = 0; k < n; k++) {
        u32 b = s == NONE ? k : from[s][k];
        if (candidate(b) && lastTarget(b) == s)
          cand.push(b);
      }
    }
    unique(cand);
    changed.clear();
  }

  bool round(Vec<u32>& cand) {
    struct Member {
      u32 b, lcp;     // the common tail with the member before it
      u32 len = ~0u;  // of a merged tail
    };
    if (cand.n < 2)
      return false;
    msort(cand, [&](u32 a, u32 b) {
      u32 n;
      return order(a, b, n) < 0;
    });
    bool any = false;
    Vec<Member> st;
    Vec<u32> run;
    auto close = [&](u32 l) {
      while (st.n > 1 && st.back().lcp > l) {
        u32 n = st.back().lcp, to;
        run.clear();
        while (st.n > 1 && st.back().lcp == n) {
          run.push(st.back().b);
          st.pop();
        }
        run.push(st.back().b);
        if (merge(run, n, to)) {
          st.back().b = to;
          st.back().lcp = std::min(st.back().lcp, n);
          st.back().len = n;
          any = true;
        }
      }
    };
    st.push(Member{cand[0], 0});
    Vec<u32> lcp;
    lcp.resize(cand.n);
    for (u32 k = 1; k < cand.n; k++)
      order(cand[k - 1], cand[k], lcp[k]);
    for (u32 k = 1; k < cand.n; k++) {
      close(lcp[k]);
      st.push(Member{cand[k], std::min(lcp[k], st.back().len)});
    }
    close(0);
    return any;
  }

  void run() {
    bool known = false;
    for (MBlock& b : f.blocks)
      known |= b.weight.n > 0;
    if (!known || f.blocks.n < 3)
      return;
    freq.assign(f.blocks.n, 0);
    for (double w : f.blocks[0].weight)
      entry += w;
    freq[0] = entry;
    for (const MBlock& b : f.blocks) {
      for (u32 k = 0; k < b.weight.n; k++)
        freq[b.succs[k]] += b.weight[k];
      i32 e = haveJump ? -1 : before(b, (i32)b.insts.n);
      if (e >= 0 && jumps(b.insts[(u32)e])) {
        jump = b.insts[(u32)e];
        haveJump = true;
      }
    }
    from.resize(f.blocks.n);
    dest.assign(f.blocks.n, -1);
    for (u32 b = 0; b < f.blocks.n; b++) {
      changed.push(b);
      for (u32 s : f.blocks[b].succs)
        from[s].push(b);
    }
    Vec<u32> cand;
    related(cand);
    if (!round(cand))
      return;
    f.cfgChanged();
    // the first time also the jumps there were before
    changed.clear();
    for (u32 b = 0; b < f.blocks.n; b++)
      changed.push(b);
    do {
      forward();
      related(cand);
    } while (round(cand));
  }
};
}  // namespace

void mergeTails(MFunc& f, Target& T) { Tails(f, T).run(); }
