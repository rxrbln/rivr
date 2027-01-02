// rivr - target independent machine code emission driver
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "comp/graph.h"
#include "codegen/emit.h"
#include "codegen/cfg.h"
#include "codegen/target.h"

namespace {
struct EmitterScratch {
  Vec<MInst*> list;
  Vec<u32> off, size, boff, pad, refs, res, chain, nextNonEmpty;
  Vec<i32> to, resolved;
  Vec<u8> reaches, aligns;
  Vec<Pair<u32, u32>> fixed;
};
static thread_local EmitterScratch emitScratch;
}  // namespace

Emitter::Emitter(MFunc& fn, Obj& ob, bool bigEndian) : f(fn), o(ob), be(bigEndian) {
  list = std::move(emitScratch.list);
  off = std::move(emitScratch.off);
  size = std::move(emitScratch.size);
  boff = std::move(emitScratch.boff);
  pad = std::move(emitScratch.pad);
  reaches = std::move(emitScratch.reaches);
  fixed = std::move(emitScratch.fixed);
  list.clear();
  off.clear();
  size.clear();
  boff.clear();
  pad.clear();
  reaches.clear();
  fixed.clear();
}
Emitter::~Emitter() {
  if (emitScratch.to.cap > 4096)
    emitScratch.to.reset();
  if (emitScratch.resolved.cap > 4096)
    emitScratch.resolved.reset();
  if (emitScratch.chain.cap > 4096)
    emitScratch.chain.reset();
  if (emitScratch.nextNonEmpty.cap > 4096)
    emitScratch.nextNonEmpty.reset();
  if (emitScratch.refs.cap > 4096)
    emitScratch.refs.reset();
  if (emitScratch.aligns.cap > 4096)
    emitScratch.aligns.reset();
  if (emitScratch.res.cap > 4096)
    emitScratch.res.reset();
  if (list.cap > 4096) {
    list.reset();
    off.reset();
    size.reset();
    boff.reset();
    pad.reset();
    reaches.reset();
    fixed.reset();
    return;
  }
  emitScratch.list = std::move(list);
  emitScratch.off = std::move(off);
  emitScratch.size = std::move(size);
  emitScratch.boff = std::move(boff);
  emitScratch.pad = std::move(pad);
  emitScratch.reaches = std::move(reaches);
  emitScratch.fixed = std::move(fixed);
}

bool Target::enableExtTable(ExtQuery q, const ExtEntry* tbl, u32 n, bool allowAll) {
  bool all = allowAll && q.match("all"), hit = false;
  for (u32 i = 0; i < n; i++)
    if (all || q.match(tbl[i].name)) {
      ext |= tbl[i].ext;
      features |= tbl[i].features;
      hit = true;
    }
  return hit;
}

void Target::addRange(u8 cls, u32 lo, u32 hi, bool rev, bool alloc, i8 saved) {
  u32 n = hi - lo + 1;
  for (u32 k = 0; k < n; k++) {
    u32 r = rev ? hi - k : lo + k;
    ri.cls[r] = cls;
    if (alloc) {
      ri.order[cls].push(r);
      ri.allocatable.set(r);
    }
    if (saved > 0)
      ri.callerSaved.set(r);
    else if (saved < 0)
      ri.calleeSaved.set(r);
  }
}

void Target::addRegs(u8 cls, const u8* regs, u32 n, u32 base, bool alloc, i8 saved) {
  for (u32 i = 0; i < n; i++) {
    u32 r = base + regs[i];
    ri.cls[r] = cls;
    if (alloc) {
      ri.order[cls].push(r);
      ri.allocatable.set(r);
    }
    if (saved > 0)
      ri.callerSaved.set(r);
    else if (saved < 0)
      ri.calleeSaved.set(r);
  }
}

void Target::setRange(RegSet& s, u32 lo, u32 hi) {
  for (u32 r = lo; r <= hi; r++)
    s.set(r);
}

void Target::setScratch(u8 cls, u32 s0, u32 s1, u8 sFree) {
  ri.scratch[cls][0] = s0;
  ri.scratch[cls][1] = s1;
  ri.scratchFree[cls] = sFree;
}

void Target::initRegs(u8 cls, const u8* order, u32 nOrder, u32 base, u32 s0, u32 s1, u8 sFree) {
  addRegs(cls, order, nOrder, base);
  setScratch(cls, s0, s1, sFree);
}

void Emitter::b8(u32 v) { buf->push((u8)v); }
void Emitter::b16(u32 v) { putN(*buf, v, 2, be); }
void Emitter::b32(u32 v) { putN(*buf, v, 4, be); }
void Emitter::b64(u64 v) { putN(*buf, v, 8, be); }
void Emitter::reloc(u16 kind, u8 skind, u32 sym, i64 addend) {
  rel->push(Reloc{buf->n, kind, skind, sym, addend});
}

// Branches to a block of only a jump go to its target, such blocks nobody
// reaches any more are dropped, then jumps to the following block (past
// empty ones) disappear and conditional branches over one are inverted.
// Every transfer is explicit before this, so only jumps reach a block.
// Debug markers are no instructions here, -g keeps the code.
void Emitter::fallthrough() {
  u32 nb = f.blocks.n;
  // table entries and inline asm are no target instructions
  auto jump = [&](const MInst& m) { return m.op != OP_TABLE && m.op != OP_ASM && !(m.flags & MF_PATCH) && isJump(m); };
  auto cond = [&](const MInst& m) { return m.op != OP_TABLE && m.op != OP_ASM && isCondBr(m); };
  auto real = [&](u32 b, MInst** last) {
    u32 n = 0;
    for (MInst& m : f.blocks[b].insts)
      if (!(m.flags & MF_DBG)) {
        n++;
        *last = &m;
      }
    return n;
  };
  Vec<i32>& to = emitScratch.to;
  to.resize(nb);
  for (u32 b = 0; b < nb; b++) {
    MInst* last = nullptr;
    to[b] = b && real(b, &last) == 1 && jump(*last) ? (i32)last->sym : -1;
  }
  Vec<i32>& resolved = emitScratch.resolved;
  resolved.assign(nb, -1);
  Vec<u32>& chain = emitScratch.chain;
  auto final = [&](u32 b) -> u32 {
    if (b >= nb)
      return b;
    if (resolved[b] >= 0)
      return (u32)resolved[b];
    chain.clear();
    u32 x = b;
    while (x < nb && to[x] >= 0 && resolved[x] == -1) {
      resolved[x] = -2;
      chain.pushFast(x);
      x = (u32)to[x];
    }
    if (x < nb && resolved[x] == -2) {
      // Cycle of jumps: stem resolves to cycle entry x; cycle nodes stay at themselves.
      bool inCycle = false;
      for (u32 c : chain) {
        if (c == x)
          inCycle = true;
        resolved[c] = inCycle ? (i32)c : (i32)x;
      }
      return (u32)resolved[b];
    }
    u32 target = (x < nb && resolved[x] >= 0) ? (u32)resolved[x] : x;
    for (u32 c : chain)
      resolved[c] = (i32)target;
    return target;
  };
  Vec<u32>& refs = emitScratch.refs;
  refs.assign(nb, 0);
  for (u32 b = 0; b < nb; b++)
    for (MInst& m : f.blocks[b].insts) {
      if (!(m.flags & MF_DBG) && (m.op == OP_TABLE || jump(m) || cond(m) || (m.flags & MF_PATCH))) {
        m.sym = final(m.sym);
        refs[m.sym]++;
      }
      if (m.flags & MF_TRAP) {
        m.coff = (i32) final((u32)m.coff);
        refs[(u32)m.coff]++;
      }
    }
  for (u32 b = 1; b < nb; b++) {
    if (to[b] < 0 || refs[b])
      continue;
    Vec<MInst>& in = f.blocks[b].insts;
    u32 k = 0;
    for (MInst& m : in)
      if (m.flags & MF_DBG)
        in[k++] = m;
    in.resize(k);
  }
  // the block that follows b in the code, past empty ones (path-compressed O(1) amortized)
  Vec<u32>& nextNonEmpty = emitScratch.nextNonEmpty;
  nextNonEmpty.resize(nb + 1);
  for (u32 i = 0; i <= nb; i++)
    nextNonEmpty[i] = i;
  auto next = [&](u32 b) -> u32 {
    u32 x = b + 1;
    MInst* last;
    while (x < nb) {
      u32 r = nextNonEmpty[x];
      if (r != x) {
        x = r;
        continue;
      }
      if (real(x, &last))
        break;
      nextNonEmpty[x] = x + 1;
      x++;
    }
    for (u32 y = b + 1; y < x;) {
      u32 ny = nextNonEmpty[y];
      nextNonEmpty[y] = x;
      y = (ny > y) ? ny : (y + 1);
    }
    return x;
  };
  for (u32 b = 0; b < nb; b++) {
    Vec<MInst>& in = f.blocks[b].insts;
    i32 last = (i32)in.n - 1;
    while (last >= 0 && (in[(u32)last].flags & MF_DBG))
      last--;
    if (last < 0 || !jump(in[(u32)last]))
      continue;
    u32 nx = next(b);
    i32 prev = last - 1;
    while (prev >= 0 && (in[(u32)prev].flags & MF_DBG))
      prev--;
    if (in[(u32)last].sym == nx || in[(u32)last].sym == b + 1) {
      u32 t = in[(u32)last].sym;
      in.erase((u32)last);
      if (refs[t])
        refs[t]--;
      // merge a single-predecessor fall-through block into b so delay-slot
      // filling can reach across the elided jump
      if (t == b + 1 && nx == b + 1 && !refs[nx] && !blockAlign(nx) && (prev < 0 || !cond(in[(u32)prev])) &&
          (!f.frameAt.n || f.frameAt[b] == f.frameAt[nx]) && f.blocks[b].savedOut == f.blocks[nx].savedIn &&
          !f.blocks[nx].isEhPad && f.blocks[b].ehPad == f.blocks[nx].ehPad &&
          f.blocks[b].ehAction == f.blocks[nx].ehAction) {
        Vec<MInst>& ni = f.blocks[nx].insts;
        bool hasTab = false;
        for (const MInst& m : ni)
          hasTab |= m.op == OP_TABLE;
        if (!hasTab) {
          for (const MInst& m : ni)
            in.push(m);
          ni.clear();
          f.blocks[b].succs = std::move(f.blocks[nx].succs);
          f.blocks[b].weight = std::move(f.blocks[nx].weight);
          f.cfgChanged();
          f.blocks[b].savedOut = f.blocks[nx].savedOut;
          b--;
        }
      }
      continue;
    }
    if (prev >= 0 && cond(in[(u32)prev]) && invertible(in[(u32)prev])) {
      MInst& br = in[(u32)prev];
      if (br.sym == nx || br.sym == b + 1) {
        invert(br);
        br.sym = in[(u32)last].sym;
        in.erase((u32)last);
      } else {
        // neither target follows: take the likelier branch on the conditional
        const MBlock& B = f.blocks[b];
        if (B.succs.n == 2 && B.weight.n == 2) {
          u32 s0 = final(B.succs[0]), s1 = final(B.succs[1]);
          if (s0 != s1 && ((br.sym == s0 && B.weight[1] > B.weight[0]) ||
                           (br.sym == s1 && B.weight[0] > B.weight[1]))) {
            invert(br);
            std::swap(br.sym, in[(u32)last].sym);
          }
        }
      }
    }
  }
}

// Block placement of the final code, after register allocation (whose
// linear order, the IR layout, keeps a loop's header first). Costs as in
// Calder and Grunwald (ASPLOS 1994), by the estimated edge frequencies
// (MBlock::weight): a taken branch 1, a jump 2 (an instruction and a taken
// branch), a fall-through 0. Chains by Pettis and Hansen's bottom-up
// placement (PLDI 1990): the costliest forward edges first join the tail
// of a chain to the head of another. Then a loop's run in a chain, from its
// header on, has the header's part moved behind a latch where that costs
// less (rotation: the latch falls into the header, the loop is entered by a
// jump), innermost loops first, and chains join again. From the entry's
// chain on, the next is the one the placed blocks reach by the heaviest
// edge; jump tables stay last.
static double edgeBranchCost(const u32* to, u32 n, i32 nx, double w0, double w1) {
  if (n == 1)
    return (i32)to[0] == nx ? 0.0 : 2 * w0;
  if (n != 2 || to[0] == to[1])
    return 0.0;
  if ((i32)to[0] == nx)
    return w1;
  if ((i32)to[1] == nx)
    return w0;
  return w0 + w1 + (w0 < w1 ? w0 : w1);
}

void placeBlocks(MFunc& f, Target& T) {
  u32 nb = f.blocks.n;
  bool known = false;
  for (MBlock& b : f.blocks)
    known |= b.weight.n > 0;
  if (!known || nb < 3)
    return;
  const Vec<Vec<u32>>& loops = naturalLoops(f);
  auto w = [&](u32 b, u32 k) {
    const MBlock& B = f.blocks[b];
    return B.weight.n == B.succs.n ? B.weight[k] : 0.0;
  };
  struct Edge {
    double w;
    u32 from, to, seq;
  };
  struct PlaceScratch {
    Vec<u8> table, skip, placed;
    Vec<u32> toOff, toData, outOff, outData, outCur, heap, order, pos, byLoopSize, run, in;
    Vec<i32> next, prev, head, tail;
    Vec<Edge> es;
  };
  static thread_local PlaceScratch ps;
  // jump tables; blocks of only a jump, which emission bypasses (to: the
  // successors past them, stored flat in CSR)
  Vec<u8>&table = ps.table, &skip = ps.skip;
  table.assign(nb, 0);
  skip.assign(nb, 0);
  for (u32 b = 0; b < nb; b++) {
    u32 n = 0;
    const MInst* last = nullptr;
    for (const MInst& m : f.blocks[b].insts)
      if (!(m.flags & MF_DBG)) {
        table[b] |= m.op == OP_TABLE;
        last = &m;
        n++;
      }
    skip[b] = b && n == 1 && f.blocks[b].succs.n == 1 && last->op != OP_TABLE && last->op != OP_ASM && T.symKind(last->op) == SYM_BLOCK;
  }
  Vec<u32>&toOff = ps.toOff, &toData = ps.toData;
  toOff.resize(nb + 1);
  toData.clear();
  for (u32 b = 0; b < nb; b++) {
    toOff[b] = toData.n;
    for (u32 s : f.blocks[b].succs) {
      for (u32 k = 0; k < nb && skip[s]; k++)
        s = f.blocks[s].succs[0];
      toData.pushFast(s);
    }
  }
  toOff[nb] = toData.n;
  Vec<Edge>& es = ps.es;
  es.clear();
  for (u32 b = 0; b < nb; b++)
    if (!skip[b]) {
      u32 s0 = toOff[b], s1 = toOff[b + 1], ns = s1 - s0;
      for (u32 k = 0; k < ns; k++) {
        u32 s = toData[s0 + k];
        if (s != b && s && !table[s] && !skip[s] && (f.blocks[b].isDeopt || !f.blocks[s].isDeopt) &&
            (!loops.n || !blockDominators(f).dominates(s, b)))
          es.pushFast(Edge{w(b, k) * (ns == 1 ? 2 : 1), b, s, es.n});
      }
    }
  msort(es, [](const Edge& x, const Edge& y) { return x.w > y.w || (x.w == y.w && x.seq < y.seq); });
  // chains as linked blocks: next, prev, the chain's head and tail
  Vec<i32>&next = ps.next, &prev = ps.prev, &head = ps.head, &tail = ps.tail;
  next.assign(nb, -1);
  prev.assign(nb, -1);
  head.resize(nb);
  tail.resize(nb);
  for (u32 k = 0; k < nb; k++)
    head[k] = tail[k] = (i32)k;
  auto setHead = [&](u32 from, i32 c) {
    for (i32 x = (i32)from; x >= 0; x = next[(u32)x])
      head[(u32)x] = c;
  };
  auto join = [&]() {
    for (const Edge& e : es) {
      // the ends know each other here, the blocks between their head afterwards
      if (next[e.from] >= 0 || prev[e.to] >= 0 || head[e.from] == (i32)e.to)
        continue;
      i32 h = head[e.from], t = tail[e.to];
      next[e.from] = (i32)e.to;
      prev[e.to] = (i32)e.from;
      tail[(u32)h] = t;
      head[(u32)t] = h;
    }
    for (u32 b = 0; b < nb; b++)
      if (prev[b] < 0)
        setHead(b, (i32)b);
  };
  join();
  // the cost of block b's branches followed by block nx (-1: none yet; the
  // heaviest successor heading another chain may join it later)
  auto cost = [&](i32 b, i32 nx) {
    if (b < 0)
      return 0.0;
    u32 s0 = toOff[(u32)b], n = toOff[(u32)b + 1] - s0;
    const u32* S = toData.p + s0;
    if (nx < 0) {
      double bw = -1;
      for (u32 k = 0; k < n; k++) {
        u32 s = S[k];
        if (s && !table[s] && head[s] == (i32)s && head[s] != head[(u32)b] && w((u32)b, k) > bw) {
          bw = w((u32)b, k);
          nx = (i32)s;
        }
      }
    }
    return edgeBranchCost(S, n, nx, n ? w((u32)b, 0) : 0, n > 1 ? w((u32)b, 1) : 0);
  };
  Vec<u32>&byLoopSize = ps.byLoopSize, &run = ps.run;
  byLoopSize.clear();
  for (u32 l = 0; l < loops.n; l++)
    byLoopSize.pushFast(l);
  msort(byLoopSize, [&](u32 x, u32 y) { return loops[x].n < loops[y].n; });
  Vec<u32>& in = ps.in;  // by block: the last loop with it, plus 1
  in.assign(nb, 0);
  bool rotated = false;
  for (u32 l : byLoopSize) {
    const Vec<u32>& body = loops[l];
    u32 h = body[0];
    if (!h || skip[h])
      continue;
    for (u32 b : body)
      in[b] = l + 1;
    run.clear();
    for (i32 x = (i32)h; x >= 0 && in[(u32)x] == l + 1; x = next[(u32)x])
      run.pushFast((u32)x);
    // run[0 .. j-1] moves behind latch run[m]: p, run[j .. m], run[0 .. j-1], nx
    i32 p = prev[h];
    u32 bj = 0, bm = 0;
    double best = 0;
    for (u32 m = 1; m < run.n; m++) {
      bool latch = false;
      for (u32 k = toOff[run[m]], e = toOff[run[m] + 1]; k < e; k++)
        latch |= toData[k] == h;
      if (!latch)
        continue;
      i32 nx = next[run[m]];
      for (u32 j = 1; j <= m; j++) {
        i32 a = (i32)run[j - 1], b = (i32)run[j], r = (i32)run[m];
        double d = cost(p, b) + cost(a, nx) + cost(r, (i32)h) - cost(p, (i32)h) - cost(a, b) - cost(r, nx);
        if (d < best) {
          best = d;
          bj = j;
          bm = m;
        }
      }
    }
    if (!bj)
      continue;
    u32 first = run[bj], last = run[bj - 1], r = run[bm];
    i32 nx = next[r];
    if (p >= 0)
      next[(u32)p] = (i32)first;
    prev[first] = p;
    next[r] = (i32)h;
    prev[h] = (i32)r;
    next[last] = nx;
    if (nx >= 0)
      prev[(u32)nx] = (i32)last;
    u32 c = (u32)head[h];
    if (c == h) {
      c = first;
      setHead(first, (i32)c);
      tail[c] = tail[h];
    }
    if (nx < 0)
      tail[c] = (i32)last;
    // a block that branches into the rotated loop, not to its first block,
    // ends its chain: its other successor may follow it
    bool falls = p < 0 || toOff[(u32)p + 1] - toOff[(u32)p] != 2;
    for (u32 k = 0; !falls && k < 2; k++)
      falls = toData[toOff[(u32)p] + k] == first;
    if (!falls) {
      next[(u32)p] = prev[first] = -1;
      tail[first] = tail[c];
      tail[c] = p;
      setHead(first, (i32)first);
    }
    rotated = true;
  }
  if (rotated)
    join();
  // chains placed from the entry's, jump tables last (CSR out-edges)
  Vec<u32>&outOff = ps.outOff, &outData = ps.outData, &outCur = ps.outCur;
  outOff.assign(nb + 1, 0);
  for (u32 i = 0; i < es.n; i++)
    if (head[es[i].to] == (i32)es[i].to)
      outOff[es[i].from + 1]++;
  for (u32 b = 0; b < nb; b++)
    outOff[b + 1] += outOff[b];
  outData.resize(outOff[nb]);
  outCur.resize(nb);
  if (nb)
    memcpy(outCur.p, outOff.p, (size_t)nb * sizeof(u32));
  for (u32 i = 0; i < es.n; i++)
    if (head[es[i].to] == (i32)es[i].to)
      outData[outCur[es[i].from]++] = i;
  Vec<u32>& heap = ps.heap;
  heap.clear();
  auto pushHeap = [&](u32 v) {
    u32 i = heap.n;
    heap.pushFast(v);
    while (i && heap[(i - 1) / 2] > v) {
      heap[i] = heap[(i - 1) / 2];
      i = (i - 1) / 2;
    }
    heap[i] = v;
  };
  auto popHeap = [&]() {
    u32 r = heap[0], v = heap.back();
    heap.pop();
    if (heap.n) {
      u32 i = 0;
      for (;;) {
        u32 l = 2 * i + 1, ri = l + 1, m = i;
        if (l < heap.n && heap[l] < v)
          m = l;
        if (ri < heap.n && heap[ri] < (m == i ? v : heap[m]))
          m = ri;
        if (m == i)
          break;
        heap[i] = heap[m];
        i = m;
      }
      heap[i] = v;
    }
    return r;
  };
  Vec<u8>& placed = ps.placed;
  placed.assign(nb, 0);
  Vec<u32>& order = ps.order;
  order.clear();
  u32 scan = 0, deoptScan = 0;
  for (u32 c = 0;;) {
    for (i32 x = (i32)c; x >= 0; x = next[(u32)x]) {
      placed[(u32)x] = 1;
      order.pushFast((u32)x);
      for (u32 k = outOff[(u32)x], e = outOff[(u32)x + 1]; k < e; k++) {
        u32 i = outData[k];
        if (!placed[es[i].to])
          pushHeap(i);
      }
    }
    i32 pick = -1;
    while (heap.n) {
      u32 i = popHeap();
      if (!placed[es[i].to]) {
        pick = (i32)es[i].to;
        break;
      }
    }
    for (; scan < nb && pick < 0; scan++)
      if (!placed[scan] && !table[scan] && !skip[scan] && !f.blocks[scan].isDeopt && head[scan] == (i32)scan)
        pick = (i32)scan;
    for (; deoptScan < nb && pick < 0; deoptScan++)
      if (!placed[deoptScan] && !table[deoptScan] && !skip[deoptScan] && head[deoptScan] == (i32)deoptScan)
        pick = (i32)deoptScan;
    if (pick < 0)
      break;
    c = (u32)pick;
  }
  for (u32 k = 0; k < nb; k++)
    if (skip[k])
      order.pushFast(k);
  for (u32 k = 0; k < nb; k++)
    if (table[k])
      order.pushFast(k);
  auto trimPlace = [&]() {
    if (nb > 1024) {
      const TrimVec vs[] = {
          TRIM_VEC(ps.table), TRIM_VEC(ps.skip), TRIM_VEC(ps.placed), TRIM_VEC(ps.toOff), TRIM_VEC(ps.toData),
          TRIM_VEC(ps.outOff), TRIM_VEC(ps.outData), TRIM_VEC(ps.outCur), TRIM_VEC(ps.heap), TRIM_VEC(ps.order),
          TRIM_VEC(ps.pos), TRIM_VEC(ps.byLoopSize), TRIM_VEC(ps.run), TRIM_VEC(ps.in), TRIM_VEC(ps.next),
          TRIM_VEC(ps.prev), TRIM_VEC(ps.head), TRIM_VEC(ps.tail), TRIM_VEC(ps.es)};
      trimVecs(vs, countof(vs));
    }
  };
  if (order.n != nb) {
    trimPlace();
    return;
  }
  bool same = true;
  for (u32 k = 0; k < nb; k++)
    same &= order[k] == k;
  if (same) {
    trimPlace();
    return;
  }
  // the blocks in their new order, block references renamed
  Vec<u32>& pos = ps.pos;
  pos.resize(nb);
  for (u32 k = 0; k < nb; k++)
    pos[order[k]] = k;
  Vec<MBlock> blocks;
  blocks.resize(nb);
  for (u32 k = 0; k < nb; k++)
    blocks[k] = std::move(f.blocks[order[k]]);
  f.blocks = std::move(blocks);
  f.cfgChanged();
  for (MBlock& b : f.blocks) {
    for (u32& x : b.succs)
      x = pos[x];
    if (b.ehPad >= 0)
      b.ehPad = (i32)pos[(u32)b.ehPad];
    for (MInst& m : b.insts) {
      if (!(m.flags & MF_DBG) && m.op != OP_ASM && (m.op == OP_TABLE || T.symKind(m.op) == SYM_BLOCK)) {
        m.sym = pos[m.sym];
        // a relative entry's base: its own table
        if (m.op == OP_TABLE)
          m.aux = pos[m.aux];
      }
      if (m.flags & MF_TRAP)
        m.coff = (i32)pos[(u32)m.coff];
    }
  }
  if (f.frameAt.n) {
    Vec<u8> at;
    for (u32 k = 0; k < nb; k++)
      at.push(f.frameAt[order[k]]);
    f.frameAt = std::move(at);
  }
  trimPlace();
}

// the cost of block B's branches to the blocks to (B's successors past
// blocks of only a jump) when block nx follows it, as placeBlocks'
static double branchCost(const MBlock& B, const Vec<u32>& to, u32 nx, double scale) {
  if (B.weight.n != B.succs.n || !to.n)
    return 0;
  return edgeBranchCost(to.p, to.n, (i32)nx, B.weight[0] * scale, to.n > 1 ? B.weight[1] * scale : 0);
}

// Tail duplication after the placement (Mueller and Whalley, "Avoiding
// unconditional jumps by code replication", PLDI 1992): a block's only
// transfer, a jump to a block of at most TAIL_DUP instructions that does not
// follow it and runs at least TAIL_RUNS times per entry of the function (an
// interpreter's operation runs that often; any jump to a lone return, no
// longer than the jump), becomes
// a copy of that block placed after it where the costs of placeBlocks fall;
// the copy takes the jump's share of the block's weights. Blocks nothing
// reaches any more are dropped. A jump through a table is copied up to
// TABLE_DUP instructions or LOOP_TABLE_DUP on hot back edges. The copies
// share the table and give the predictor a separate history per site
// (Ertl and Gregg, "The Structure and
// Performance of Efficient Interpreters", JILP 2003).
const u32 TAIL_DUP = 4, TABLE_DUP = 8, LOOP_TABLE_DUP = 32;
const double TAIL_RUNS = 1.0 / 64;
void duplicateTails(MFunc& f, Target& T) {
  u32 nb = f.blocks.n;
  if (nb < 2)
    return;
  auto real = [](const MInst& m) { return !(m.flags & MF_DBG); };
  auto toBlock = [&](const MInst& m) { return m.op != OP_TABLE && m.op != OP_ASM && !(m.flags & MF_PATCH) && T.symKind(m.op) == SYM_BLOCK; };
  Vec<u32> len;
  Vec<i32> lastAt;
  Vec<u8> skip, ok, viaTable;
  len.resize(nb);
  lastAt.resize(nb);
  skip.resize(nb);
  ok.resize(nb);
  viaTable.assign(nb, 0);
  u32 ops = 0;
  for (u32 b = 0; b < nb; b++) {
    const MBlock& B = f.blocks[b];
    len[b] = 0;
    lastAt[b] = -1;
    ok[b] = b && !(f.frameAt.n && (frameEnters(f.frameAt[b]) || frameLeaves(f.frameAt[b]))) && B.savedIn == B.savedOut;
    for (u32 j = 0; j < B.insts.n; j++)
      if (real(B.insts[j])) {
        len[b]++;
        ops += B.insts[j].op != OP_TABLE;
        lastAt[b] = (i32)j;
        ok[b] &= B.insts[j].op != OP_TABLE && B.insts[j].op != OP_ASM && !(B.insts[j].flags & (MF_PATCH | MF_TRAP)) && !T.onePlace(B.insts[j]);
        if (toBlock(B.insts[j])) {
          const MBlock& R = f.blocks[B.insts[j].sym];
          viaTable[b] |= R.insts.n && R.insts[0].op == OP_TABLE;
        }
      }
    skip[b] = b && len[b] == 1 && B.succs.n == 1 && toBlock(B.insts[(u32)lastAt[b]]);
    // every transfer explicit, the weights known
    ok[b] &= len[b] && len[b] <= (viaTable[b] ? LOOP_TABLE_DUP : TAIL_DUP) && !skip[b] &&
             (!B.succs.n || ((viaTable[b] || toBlock(B.insts[(u32)lastAt[b]])) && B.weight.n == B.succs.n));
  }
  auto fwd = [&](u32 s) {
    for (u32 k = 0; k < nb && skip[s]; k++)
      s = f.blocks[s].succs[0];
    return s;
  };
  Vec<Vec<u32>> to;
  Vec<double> in;
  to.resize(nb);
  in.assign(nb, 0);
  for (u32 b = 0; b < nb; b++) {
    const MBlock& B = f.blocks[b];
    for (u32 k = 0; k < B.succs.n; k++) {
      u32 s = fwd(B.succs[k]);
      to[b].push(s);
      ok[b] &= s != b;
      if (!skip[b] && B.weight.n == B.succs.n)
        in[s] += B.weight[k];
    }
  }
  // the block that follows b in the code
  Vec<u32> nxt;
  nxt.resize(nb);
  for (u32 b = nb, x = nb; b-- > 0;) {
    nxt[b] = x;
    if (len[b] && !skip[b])
      x = b;
  }
  double entry = 0;
  for (double x : f.blocks[0].weight)
    entry += x;
  if (entry <= 0)
    return;
  Vec<i32> copyOf;
  copyOf.assign(nb, -1);
  Vec<u8> src;
  src.assign(nb, 0);
  Vec<MBlock> copies;
  Vec<u32> copyFrom;
  // the most frequent jumps first (as Pettis and Hansen place the heaviest edges first, PLDI
  // 1990): a block takes its own target's copy before the blocks that jump to it copy it
  Vec<u32> byWeight;
  for (u32 p = 0; p < nb; p++)
    if (!skip[p] && len[p] && f.blocks[p].succs.n == 1 && f.blocks[p].weight.n == 1 && toBlock(f.blocks[p].insts[(u32)lastAt[p]]))
      byWeight.push(p);
  msort(byWeight, [&](u32 a, u32 b) { return f.blocks[a].weight[0] > f.blocks[b].weight[0]; });
  u32 budget = ops / 4, edges = ops;
  for (u32 p : byWeight) {
    MBlock& P = f.blocks[p];
    if (src[p])
      continue;
    u32 s = to[p][0];
    double w = P.weight[0];
    if (s == nxt[p] || !ok[s] || copyOf[s] >= 0 || in[s] <= 0 ||
        (w < entry * TAIL_RUNS && (len[s] > 1 || f.blocks[s].succs.n)))
      continue;
    MBlock& S = f.blocks[s];
    // Allow TABLE_DUP instructions per jump saved per entry. Bound both
    // extra instructions and the successor lists of large tables.
    u32 cost = len[s] > TABLE_DUP ? len[s] - 1 : 0;
    if (cost && (cost > budget || S.succs.n > edges || w * TABLE_DUP < len[s] * entry || !blockDominators(f).dominates(s, p)))
      continue;
    double share = w < in[s] ? w / in[s] : 1;
    if (!viaTable[s] && 2 * w + branchCost(S, to[s], nxt[s], share) - branchCost(S, to[s], nxt[p], share) <= 0)
      continue;
    // the target's hazards where the code of p runs into the copy
    bool hazard = false;
    u32 da = 0;
    for (u32 j = (u32)lastAt[p]; j-- > 0 && da < TAIL_DUP && !hazard;) {
      if (!real(P.insts[j]))
        continue;
      u32 db = 0;
      for (const MInst& m : S.insts)
        if (real(m))
          hazard |= T.hazard(&P.insts[j], &m) > da + db++;
      da++;
    }
    if (hazard)
      continue;
    budget -= cost;
    if (cost)
      edges -= S.succs.n;
    copies.push(S.covered());
    MBlock& C = copies.back();
    C.savedIn = C.savedOut = S.savedIn;
    for (const MInst& m : S.insts)
      C.insts.push(m);
    for (u32 k = 0; k < S.succs.n; k++) {
      C.succs.push(S.succs[k]);
      C.weight.push(S.weight[k] * share);
      S.weight[k] *= 1 - share;
    }
    in[s] -= w;
    copyOf[p] = (i32)copyFrom.n;
    copyFrom.push(s);
    src[s] = 1;
  }
  if (!copies.n)
    return;
  // blocks still reached: from the entry, by references and successors
  Vec<u32> refs;
  refs.assign(nb, 0);
  refs[0] = 1;
  auto count = [&](const MBlock& B) {
    for (u32 s : B.succs)
      refs[s]++;
    for (const MInst& m : B.insts)
      if (real(m) && m.op != OP_ASM && (m.op == OP_TABLE || T.symKind(m.op) == SYM_BLOCK))
        refs[m.sym]++;
  };
  for (u32 b = 0; b < nb; b++)
    count(f.blocks[b]);
  for (u32 p = 0; p < nb; p++)
    if (copyOf[p] >= 0) {
      const MBlock& P = f.blocks[p];
      refs[P.succs[0]]--;
      refs[P.insts[(u32)lastAt[p]].sym]--;
    }
  for (const MBlock& C : copies)
    count(C);
  Vec<u32> pos, cpos;
  pos.resize(nb);
  cpos.resize(copies.n);
  Vec<u8> dead;
  dead.resize(nb);
  u32 n = 0;
  for (u32 b = 0; b < nb; b++) {
    dead[b] = b && !refs[b] && src[b];
    pos[b] = n;
    n += !dead[b];
    if (copyOf[b] >= 0)
      cpos[(u32)copyOf[b]] = n++;
  }
  Vec<MBlock> blocks;
  blocks.resize(n);
  Vec<u8> at;
  for (u32 b = 0; b < nb; b++) {
    if (!dead[b]) {
      if (f.frameAt.n)
        at.push(f.frameAt[b]);
      blocks[pos[b]] = std::move(f.blocks[b]);
    }
    if (copyOf[b] >= 0) {
      u32 c = (u32)copyOf[b];
      if (f.frameAt.n)
        at.push(f.frameAt[copyFrom[c]]);
      blocks[cpos[c]] = std::move(copies[c]);
    }
  }
  for (MBlock& B : blocks) {
    for (u32& x : B.succs)
      x = pos[x];
    if (B.ehPad >= 0)
      B.ehPad = (i32)pos[(u32)B.ehPad];
    for (MInst& m : B.insts) {
      if (real(m) && m.op != OP_ASM && (m.op == OP_TABLE || T.symKind(m.op) == SYM_BLOCK)) {
        m.sym = pos[m.sym];
        if (m.op == OP_TABLE)
          m.aux = pos[m.aux];
      }
      if (m.flags & MF_TRAP)
        m.coff = (i32)pos[(u32)m.coff];
    }
  }
  for (u32 p = 0; p < nb; p++)
    if (copyOf[p] >= 0) {
      MBlock& P = blocks[pos[p]];
      u32 c = cpos[(u32)copyOf[p]];
      P.succs[0] = c;
      P.insts[(u32)lastAt[p]].sym = c;
    }
  f.blocks = std::move(blocks);
  f.cfgChanged();
  if (f.frameAt.n)
    f.frameAt = std::move(at);
}

// fetch cycles of n bytes from address a, w bytes a cycle within aligned
// blocks of b bytes
static u32 fetchCycles(u32 a, u32 n, u32 w, u32 b) {
  u32 c = 0;
  while (n) {
    u32 s = b - a % b < n ? b - a % b : n;
    c += (s + w - 1) / w;
    a += s;
    n -= s;
  }
  return c;
}

u64 Emitter::maxBytes() {
  Vec<u8> tmp;
  Vec<Reloc> rl;
  Vec<u8>* b0 = buf;
  Vec<Reloc>* r0 = rel;
  buf = &tmp;
  rel = &rl;
  boff.assign(f.blocks.n + 1, 1u << 30);
  u64 n = 0;
  for (const MBlock& b : f.blocks)
    for (const MInst& m : b.insts) {
      tmp.clear();
      if (m.op == OP_TABLE)
        n += 4;
      else if (m.op == OP_ASM)
        n += (*f.asms)[m.sym].bytes.n;
      else if (!(m.flags & MF_DBG))
        encode(m, 2, 0);
      n += tmp.n;
    }
  buf = b0;
  rel = r0;
  boff.clear();
  return n;
}

void Emitter::run() {
  fallthrough();
  beforeDelaySlots();
  delaySlots();
  prepare();
  u32 nb = f.blocks.n;
  boff.resize(nb + 1);
  pad.assign(nb, 0);
  static thread_local Vec<u8> head;
  head.assign(nb, 0);
  // -Os / -O0: no loop alignment padding, functions at the instruction alignment
  const bool noLoopPad = f.size || !f.level;
  u32 la = noLoopPad ? 0 : f.loopAlign ? f.loopAlign
                                       : loopAlign(),
      ll = noLoopPad ? 0 : loopLine(), lops = noLoopPad ? 0 : loopLineOps(),
      fw = noLoopPad ? 0 : f.fetch, fb = f.fetchBlock;
  u32 lp = f.loopAlign ? f.loopPad : loopPad();
  if (ll > o.textAlign)
    o.textAlign = ll;
  // loop heads: the first block with code of a natural loop, where its
  // iterations restart; not a cold block laid out later jumping back. A
  // loop's last block: the latest of its blocks branching back to its head
  static thread_local Vec<u32> last, back;
  last.assign(nb, 0);
  back.resize(nb);
  if (la || ll || fw) {
    for (const Vec<u32>& body : naturalLoops(f)) {
      u32 top = nb;
      for (u32 b : body)
        for (MInst& m : f.blocks[b].insts)
          if (!(m.flags & MF_DBG) && b < top)
            top = b;
      for (u32 b : body)
        for (u32 j = 0; j < f.blocks[b].insts.n; j++) {
          MInst& m = f.blocks[b].insts[j];
          if (!(m.flags & MF_DBG) && m.op != OP_TABLE && m.op != OP_ASM && (isJump(m) || isCondBr(m)) && m.sym == top &&
              (!head[top] || b > last[top] || (b == last[top] && j > back[top]))) {
            head[top] = 1;
            last[top] = b;
            back[top] = j;
          }
        }
    }
  }
  // innermost loops (no other head within) of at most a line that would
  // cross one start at the next (the loop's size from the previous layout)
  static thread_local Vec<u8> inner;
  inner.assign(nb, 0);
  if (ll || fw)
    for (u32 h = 1; h < nb; h++) {
      if (!head[h])
        continue;
      // a remainder loop runs fewer iterations than padding before it costs
      inner[h] = !f.blocks[h].rem;
      for (u32 b = h + 1; b <= last[h]; b++)
        if (head[b])
          inner[h] = 0;
    }
  // loops with others within
  static thread_local Vec<u8> outer;
  outer.assign(nb, 0);
  for (u32 h = nb, next = nb; h-- > 0;)
    if (head[h]) {
      outer[h] = next <= last[h];
      next = h;
    }
  // the fetch placement and the loop alignment pad where no instruction
  // runs the nops: before a block the code before does not fall into (a
  // jump, no successors), for a loop entered by falling through at the
  // nearest such block before it (the code between moves along) or before
  // the function (nb), one loop per place; an innermost loop without one pads
  // before its head (970FX User's Manual 6.2: branch targets at fetch block
  // boundaries)
  static thread_local Vec<u32> host, carry;
  u32 ja = f.size || f.level < 2 ? 0 : jumpAlign();
  static thread_local Vec<u8> apart;  // no code falls into it
  apart.assign(nb, 0);
  host.assign(nb, ~0u);
  carry.assign(nb + 1, 0);
  if (fw || la || ll || ja) {
    u32 gap = nb;
    bool falls = false, seen = false;
    Vec<u8> used;
    used.assign(nb + 1, 0);
    for (u32 b = 0; b < nb; b++) {
      const MInst* lastM = nullptr;
      for (const MInst& m : f.blocks[b].insts)
        if (!(m.flags & MF_DBG))
          lastM = &m;
      if (!lastM)
        continue;
      if (seen && !falls)
        gap = b, apart[b] = 1;
      if ((((fw || ll) && inner[b]) || (la && head[b] && b && !f.blocks[b].rem)) && !used[gap]) {
        used[gap] = 1;
        host[b] = gap;
      }
      falls = lastM->op != OP_TABLE && lastM->op != OP_ASM && !isJump(*lastM) && f.blocks[b].succs.n;
      seen = true;
    }
  }
  // of the jump targets, those estimated to run at least TAIL_RUNS as often as the function
  double entry = 0;
  for (double x : f.blocks[0].weight)
    entry += x;
  if (ja && entry > 0) {
    Vec<double> in;
    in.assign(nb, 0);
    for (const MBlock& B : f.blocks)
      if (B.weight.n == B.succs.n)
        for (u32 k = 0; k < B.succs.n; k++)
          in[B.succs[k]] += B.weight[k];
    for (u32 b = 1; b < nb; b++)
      if (apart[b] && in[b] < entry * TAIL_RUNS)
        apart[b] = 0;
  }
  u32 fa = f.size ? codeAlign() : funcAlign() > la ? funcAlign()
                                                   : la;
  bool heads = false;
  for (u8 h : head)
    heads |= h != 0;
  if (heads)
    fa = loopFuncAlign(fa);
  u32 base0 = o.text.n + lead(fa);
  base = base0;
  // span: an innermost loop's bytes; with a fetch model those fetched per
  // iteration, from the back edge's destination (from bytes past the head)
  // through its delay slot
  static thread_local Vec<u32> span, from, icnt, bstart;
  span.assign(nb, 0);
  from.assign(nb, 0);
  icnt.assign(nb, 0);
  bstart.resize(nb + 1);
  for (u32 b = 0; b < nb; b++) {
    bstart[b] = from[b] = list.n;
    for (MInst& m : f.blocks[b].insts)
      list.push(&m);
  }
  bstart[nb] = list.n;
  for (u32 h = 0; h < nb; h++)
    if (inner[h]) {
      back[h] += from[last[h]];
      if (lops)
        for (u32 i = bstart[h], e = bstart[last[h] + 1]; i < e; i++)
          if (!(list[i]->flags & MF_DBG) && list[i]->op != OP_TABLE)
            icnt[h]++;
    }
  auto overOps = [&](u32 h, u32 startOff) {
    u32 prev = ~0u, cnt = 0;
    for (u32 i = bstart[h], e = bstart[last[h] + 1]; i < e; i++) {
      if ((list[i]->flags & MF_DBG) || list[i]->op == OP_TABLE)
        continue;
      u32 w = (startOff + (off[i] - boff[h])) / ll;
      if (w != prev) {
        prev = w;
        cnt = 1;
      } else if (++cnt > lops)
        return true;
    }
    return false;
  };
  from.fill(0);
  off.resize(list.n);
  size.resize(list.n);
  reaches.resize(list.n);
  for (u32 i = 0; i < list.n; i++)
    reaches[i] = (list[i]->flags & MF_PATCH) ? 1 : 0;
  static thread_local Vec<u8> tmp;
  static thread_local Vec<Reloc> dummy;
  tmp.clear();
  dummy.clear();
  buf = &tmp;
  rel = &dummy;
  // blocks that align: loop heads where they stand, others' hosts
  enum : u8 { AL_NONE,
              AL_FALLS,
              AL_JUMPS };
  Vec<u8>& aligns = emitScratch.aligns;
  Vec<u32>& res = emitScratch.res;
  aligns.assign(nb, AL_NONE);
  res.assign(nb, 0);
  if (shrink && la > 4) {
    u32 firstPair = nb;
    for (u32 b = 0; b < nb && firstPair == nb; b++)
      for (const MInst& m : f.blocks[b].insts)
        if (!(m.flags & MF_DBG) && isPair(m)) {
          firstPair = b;
          break;
        }
    if (firstPair < nb) {
      for (u32 b = firstPair + 1; b < nb; b++)
        if (head[b] && !f.blocks[b].rem && (host[b] == b || (host[b] == ~0u && !outer[b])))
          aligns[b] = host[b] == b ? AL_JUMPS : AL_FALLS;
      for (u32 h = 0; h < nb; h++)
        if (head[h] && host[h] < h && host[h] > firstPair)
          aligns[host[h]] = AL_JUMPS;
    }
  }
  constexpr u32 placementRounds = 8;
  bool moved = false;
  for (u32 round = 0, changed = 1; changed; round++) {
    u32 pos = 0, k = 0;
    base = base0 + carry[nb];
    changed = 0;
    startPass();
    for (u32 b = 0; b < nb; b++) {
      u32 old = pad[b];
      pad[b] = 0;
      if (head[b] && b && la && !f.blocks[b].rem && !(outer[b] && host[b] == ~0u)) {
        u32 p = (la - (base + pos) % la) % la;
        if (p <= (host[b] == ~0u ? std::min(lp, fallPad()) : lp))
          pad[b] = p;
      } else if (ja && apart[b] && !carry[b]) {
        u32 p = (ja - (base + pos) % ja) % ja;
        pad[b] = p <= jumpPad() ? p : p % (ja / 2);
      }
      pad[b] += carry[b];
      // the line placement settles in a few rounds, then stays
      if (inner[b] && round >= placementRounds)
        pad[b] = old;
      else if (inner[b] && span[b] && (fw || ll)) {
        u32 q = 0;
        if (fw) {
          // the least padding to the fewest fetch cycles per iteration
          u32 best = ~0u;
          for (u32 p = 0; p < fb; p += codeAlign())
            if (u32 c = fetchCycles(base + pos + p + from[b], span[b], fw, fb); c < best) {
              best = c;
              q = p;
            }
        }
        // keep short loops in one ll line; when a loop has more ops than fit
        // in one op-cache window, shift it so no ll window exceeds lops
        if (ll) {
          u32 len = from[b] + span[b];
          u32 cur = base + pos + (fw ? q : pad[b]);
          if (lops && icnt[b] > lops) {
            if (overOps(b, cur)) {
              u32 step = la ? la : codeAlign();
              for (u32 d = step; d < ll; d += step)
                if (!overOps(b, cur + d)) {
                  q = (cur + d) - (base + pos);
                  break;
                }
            }
          } else if (len <= ll && cur % ll + len > ll)
            q = ll - (base + pos) % ll;
        }
        if (host[b] == b || host[b] == ~0u) {
          if (fw || q > pad[b])
            pad[b] = q;
        } else if (q) {
          u32 m = ll > fb ? ll : fb;
          carry[host[b]] = (carry[host[b]] + q) % m;
          changed = 1;
        }
      }
      // a head the code before falls into moves along by padding at its host
      if (u32 g = host[b]; head[b] && g != b && g != ~0u && !((fw || ll) && inner[b])) {
        u32 m = ll > la ? ll : la;
        if (round < placementRounds && pad[b] % m) {
          carry[g] = (carry[g] + pad[b]) % m;
          changed = 1;
        }
        pad[b] = 0;
      }
      if (aligns[b] == AL_FALLS) {
        pad[b] = (4 - (base + pos) % 4) % 4 + la - 4;
      } else if (aligns[b]) {
        res[b] = (base + pos + pad[b]) % la;
        while (pad[b] < la - 4 + res[b])
          pad[b] += la;
      }
      if (inner[b] && pad[b] != old)
        changed = 1;
      if (u32 ba = blockAlign(b))
        pad[b] += (ba - (base + pos + pad[b]) % ba) % ba;
      // jump tables align to their entries (16-bit instructions before)
      u32 te = f.blocks[b].insts.n && f.blocks[b].insts[0].imm ? tableAbsSize() : 4;
      if (f.blocks[b].insts.n && f.blocks[b].insts[0].op == OP_TABLE)
        pad[b] += (te - (base + pos + pad[b]) % te) % te;
      pos += pad[b];
      boff[b] = pos;
      for (u32 j = 0; j < f.blocks[b].insts.n; j++, k++) {
        if (list[k]->flags & MF_PATCH)
          pos += patchAlignPad(base + pos);
        if (round && !(list[k]->flags & MF_DBG) && list[k]->op != OP_TABLE && list[k]->op != OP_ASM && fixedSize(*list[k])) {
          off[k] = pos;
          pos += size[k];
          continue;
        }
        tmp.clear();
        dummy.clear();
        if (list[k]->op == OP_TABLE && list[k]->imm && tableAbsSize() == 8)
          b64(0);
        else if (list[k]->op == OP_TABLE)
          b32(0);
        else if (list[k]->op == OP_ASM)
          for (u8 byte : (*f.asms)[list[k]->sym].bytes)
            b8(byte);
        else if (!(list[k]->flags & MF_DBG))
          encode(*list[k], reaches[k], pos);
        if (round && tmp.n != size[k])
          changed = 1;
        off[k] = pos;
        size[k] = tmp.n;
        pos += tmp.n;
      }
    }
    boff[nb] = pos;
    for (u32 h = 0; h < nb; h++)
      if (inner[h]) {
        u32 s = boff[last[h] + 1] - boff[h], a = 0;
        if (fw) {
          const MInst& m = *list[back[h]];
          a = (u32)(dest(m) - boff[h]);
          s = off[back[h]] + size[back[h]] + (m.ds & DS_SLOT ? slotBytes() : 0) - boff[h] - a;
        }
        if (s != span[h] || a != from[h]) {
          span[h] = s;
          from[h] = a;
          changed = 1;
        }
      }
    for (u32 i = 0; i < list.n; i++) {
      MInst& m = *list[i];
      if ((m.flags & MF_DBG) || m.op == OP_TABLE || m.op == OP_ASM || (!isJump(m) && !isCondBr(m)))
        continue;
      u8 need = relax(m, dest(m) - (i64)off[i]);
      if (need > reaches[i]) {
        reaches[i] = need;
        changed = 1;
      }
    }
    // Move padding off fall-through paths once placement settles, then relax branches again.
    if (!changed && !moved && !shrink && round + 1 < placementRounds && !fw && la && ll > la) {
      moved = true;
      u32 outer = 0, prevEnd = 0;
      for (u32 h = 1; h < nb; h++) {
        if (!head[h] || f.blocks[h].rem)
          continue;
        if (!inner[h]) {
          outer = h;
          continue;
        }
        // Padding at last + 1 still counts towards the preceding loop's span.
        if (u32 g = host[h]; g > prevEnd && g < h && pad[h]) {
          carry[g] = (carry[g] + pad[h]) % ll;
          changed = 1;
        }
        prevEnd = last[h] + 1;
        // Without a gap, move whole alignment units to the outer entry.
        if (!outer || last[outer] < last[h] || host[h] != ~0u || pad[h] < la)
          continue;
        u32 shift = pad[h] / la * la;
        for (u32 j = outer + 1; shift && j < h; j++)
          if (inner[j]) {
            if (lops && icnt[j] > lops) {
              if (overOps(j, base + boff[j] + shift))
                shift = 0;
            } else if (span[j] <= ll && (base + boff[j] + shift) % ll + span[j] > ll)
              shift = 0;
          }
        if (shift) {
          u32 g = host[outer] == ~0u ? outer : host[outer];
          carry[g] += shift;
          changed = 1;
        }
        outer = 0;
      }
    }
  }
  u32 used = fa;
  for (u32 b = 0; b < nb; b++)
    if (ll && inner[b] && span[b] > la)
      used = std::max(used, ll);
  o.usedAlign = std::max(o.usedAlign, used);
  o.padByte = padByte();
  for (u32 b = 0; shrink && b < nb; b++) {
    if (!head[b])
      continue;
    // (a short loop at a multiple of la crosses no line)
    if (ll && inner[b] && span[b] > la)
      placed = boff[b];
    if (host[b] != b && host[b] != ~0u)
      fixed.push(Pair<u32, u32>{host[b] == nb ? 0 : boff[host[b]], boff[b]});
  }
  buf = &o.text;
  rel = &o.relocs;
  leadIn(lead(fa), fa);
  nops(carry[nb]);
  u32 start = o.text.n;
  base = start;
  startPass();
  rel = &o.relocs;
  ObjFunc& of = o.funcs[f.index];
  u32 lastLine = 0, lastFile = 0;
  bool began = false;  // the body
  // variable ranges follow the markers
  Vec<i32> open;
  Vec<Pair<u32, u32>> term;  // the ranges of MF_TERM
  auto closeVar = [&](u32 v) {
    if (v >= open.n || open[v] < 0)
      return;
    of.vars[(u32)open[v]].end = o.text.n;
    open[v] = -1;
  };
  // a shrink-wrapped frame: the CFI state each block's code starts in, the
  // body's within the frame's region, else the entry's
  bool wrapped = f.frameAt.n, regs = f.savedSets.n, body = false, first = false;
  u32 cb = 0, saved = 0;
  auto ends = [&]() {
    u8 a = wrapped ? f.frameAt[cb] : (u8)FA_NONE;
    if (!first && a != FA_NONE)
      body = a == FA_SAVE || a == FA_IN;
    if (!first)
      saved = f.blocks[cb].savedOut;
  };
  u32 accPad = 0, accRes = 0;
  u8 accAlign = 0;
  for (u32 b = 0, k = 0; b < nb; b++) {
    accPad += pad[b];
    if (aligns[b] && aligns[b] >= accAlign) {
      accAlign = aligns[b];
      accRes = res[b];
    }
    u32 bn = f.blocks[b].insts.n;
    if (!bn)
      continue;
    if (accPad && accAlign) {
      nops(accPad - (la - 4) - accRes);
      alignMark(la - 4);
      nops(la - 4);
      nops(accRes);
    } else if (accPad) {
      nops(accPad);
    }
    accPad = 0;
    accAlign = 0;
    accRes = 0;
    if (wrapped || regs) {
      if (k)
        ends();
      cb = b;
      first = true;
    }
    for (u32 j = 0; j < bn; j++, k++) {
      const MInst& m = *list[k];
      if (m.flags & MF_PATCH) {
        if (u32 pp = patchAlignPad(o.text.n))
          nops(pp);
      }
      u32 before = o.text.n;
      if ((wrapped || regs) && first && !(m.flags & MF_DBG) && m.op != OP_TABLE) {
        first = false;
        u8 a = wrapped ? f.frameAt[cb] : (u8)FA_NONE;
        bool want = a == FA_NONE ? body : a == FA_IN || a == FA_LEAVE;
        if (want != body)
          for (CfiEvent e : want ? f.cfiBody : f.cfiEntry) {
            e.off = before;
            of.cfi.push(e);
          }
        body = want;
        // the registers saved apart that the block starts with
        u32 in = f.blocks[cb].savedIn;
        for (u32 k = 0; in != saved && k < f.savedCfi.n; k++) {
          const CfiEvent& e = f.savedCfi[k];
          bool w = f.savedSets[in].has(e.off);
          if (w != f.savedSets[saved].has(e.off))
            of.cfi.push(w ? CfiEvent{before, CFI_SAVE, e.reg, e.val} : CfiEvent{before, CFI_RESTORE, e.reg, 0});
        }
        saved = in;
      }
      if (m.flags & MF_DBG) {
        if (m.op == OP_SAFEPOINT) {
          u32 at = before - behindCall;
          if (!o.safepoints.n || o.safepoints.back().off != at || o.safepoints.back().id != m.sym)
            o.safepoints.push(SafepointEntry{at, m.sym, o.safepointLocs.n, 0});
          SafepointEntry& sp = o.safepoints.back();
          for (u32 p = 0, n = m.nu + m.aux; p < n; p++) {
            u32 j = 0;
            while (safepointPlace(m, j) != p)
              j++;
            o.safepointLocs.push(j < m.nu ? SafepointLoc{0, (u8)m.r[j], 0} : SafepointLoc{1, 0, (i32)f.slots[m.r[j]].offset});
            sp.locCnt++;
          }
          continue;
        }
        closeVar(m.sym);
        if (dbgPieces(m)) {
          VarRange r{m.sym, before, before, (u8)dbgPieces(m), {0, 0}, {0, 0}, {0, 0}};
          for (u32 p = 0; p < r.pieces; p++) {
            r.kind[p] = (u8)dbgKind(m, p);
            i64 val = p ? m.coff : m.imm;
            switch (r.kind[p]) {
            case DK_REG: r.reg[p] = m.r[p]; break;
            case DK_SPILL:
              // a slot sized at run time has no frame offset
              if (f.slots[m.r[p]].scalable)
                r.kind[p] = DK_NONE;
              r.val[p] = f.slots[m.r[p]].offset - f.cfaFromSP;
              break;
            case DK_SLOTADDR: r.val[p] = f.slots[(u32)val].offset - f.cfaFromSP; break;
            default: r.val[p] = val;
            }
          }
          if (open.n <= m.sym) {
            u32 n = open.n;
            open.resize(m.sym + 1);
            for (u32 v = n; v < open.n; v++)
              open[v] = -1;
          }
          open[m.sym] = (i32)of.vars.n;
          of.vars.push(r);
        }
        continue;
      }
      // a row where the source line changes and where the body starts, behind the
      // entry's first instruction and its saves; one address keeps its last row
      bool starts = !began && k && size[k] && m.line && !(m.cfi & (CFI_DEF | CFI_SAVE));
      if (m.line && (m.line != lastLine || m.file != lastFile || starts)) {
        began |= starts;
        LineRow r{before, m.file, m.line, starts};
        if (o.lines.n && o.lines.back().off == before)
          o.lines.back() = r;
        else
          o.lines.push(r);
        lastLine = m.line;
        lastFile = m.file;
      }
      if (m.cfi & CFI_REMEMBER)
        of.cfi.push(CfiEvent{before, CFI_REMEMBER, 0, 0});
      u32 nrel = o.relocs.n;
      behindCall = 0;
      if (m.op == OP_TABLE && m.imm)
        tableAbs(boff[m.sym]);
      else if (m.op == OP_TABLE)
        b32((u32)(boff[m.sym] - boff[m.aux]));
      else if (m.op == OP_ASM)
        for (u8 byte : (*f.asms)[m.sym].bytes)
          b8(byte);
      else {
        if (m.flags & MF_PATCH)
          o.patchSites.push(PatchSite{before, (u32)m.coff});
        if (m.flags & MF_TRAP)
          o.trapTable.push(TrapSite{before, base + boff[(u32)m.coff]});
        encode(m, reaches[k], off[k]);
      }
      if (m.flags & MF_HERE)
        for (u32 r = nrel; r < o.relocs.n; r++)
          o.relocs[r].addend += before - start;
      if (o.text.n - before != size[k])
        fatal("internal: instruction size changed during emission");
      u32 after = o.text.n;
      if (m.site && after > before) {
        if (of.sites.n && of.sites.back().site == m.site && of.sites.back().end == before)
          of.sites.back().end = after;
        else
          of.sites.push(SiteRange{m.site, before, after});
      }
      if (m.flags & MF_TERM)
        term.push(makePair(before - start, after - start));
      if (m.cfi & CFI_DEF)
        of.cfi.push(CfiEvent{after, CFI_DEF, 0, m.coff});
      if (m.cfi & CFI_SAVE)
        of.cfi.push(CfiEvent{after, CFI_SAVE, m.creg, (m.cfi & CFI_DEF) ? -m.coff : m.coff});
      if (m.cfi & CFI_RESTORE)
        of.cfi.push(CfiEvent{after, CFI_RESTORE, m.creg, 0});
      if (m.cfi & CFI_RESTATE)
        of.cfi.push(CfiEvent{after, CFI_RESTATE, 0, 0});
      if (m.cfi & CFI_WINDOW)
        of.cfi.push(CfiEvent{after, CFI_WINDOW, m.creg, m.coff});
      if (m.cfi & CFI_REG)
        of.cfi.push(CfiEvent{after, CFI_REG, m.creg, m.coff});
      if (m.cfi & CFI_CFAREG)
        of.cfi.push(CfiEvent{after, CFI_CFAREG, m.creg, m.coff});
    }
  }
  for (u32 v = 0; v < open.n; v++)
    closeVar(v);
  for (MSlot& s : f.slots)
    of.slotFb.push(s.offset - f.cfaFromSP);
  of.name = f.name;
  of.off = start;
  of.size = o.text.n - start;
  of.align = used;
  of.emitted = true;
  of.line = f.line;
  of.file = f.file;
  if (o.trapTable.n >= 2) {
    bool sorted = true;
    for (u32 k = 1; k < o.trapTable.n; k++)
      if (o.trapTable[k].faultOff < o.trapTable[k - 1].faultOff) {
        sorted = false;
        break;
      }
    if (!sorted)
      msort(o.trapTable, [](const TrapSite& a, const TrapSite& b) { return a.faultOff < b.faultOff; });
  }
  if (f.hasEh || term.n) {
    auto site = [&](u32 s, u32 e, u32 lp, u32 action) {
      EhSite* last = of.ehSites.n ? &of.ehSites.back() : nullptr;
      if (last && last->start + last->len == s && last->lp == lp && last->action == action)
        last->len += e - s;
      else if (e > s)
        of.ehSites.push(EhSite{s, e - s, lp, action});
    };
    for (u32 b = 0, t = 0; b < nb; b++) {
      const MBlock& mb = f.blocks[b];
      u32 s = boff[b];
      auto cover = [&](u32 e) {
        if (mb.ehPad >= 0)
          site(s, e, boff[(u32)mb.ehPad], mb.ehAction);
      };
      for (; t < term.n && term[t].first < boff[b + 1]; t++) {
        cover(term[t].first);
        site(term[t].first, term[t].second, EhSite::TERM, 0);
        s = term[t].second;
      }
      cover(boff[b + 1]);
    }
  }
  const TrimVec vecs[] = {
      TRIM_VEC(head),
      TRIM_VEC(last),
      TRIM_VEC(back),
      TRIM_VEC(inner),
      TRIM_VEC(outer),
      TRIM_VEC(host),
      TRIM_VEC(carry),
      TRIM_VEC(apart),
      TRIM_VEC(span),
      TRIM_VEC(from),
      TRIM_VEC(icnt),
      TRIM_VEC(bstart),
      TRIM_VEC(tmp),
      TRIM_VEC(dummy),
  };
  trimVecs(vecs, countof(vecs));
}

void printMFunc(Target& T, IRModule& M, MFunc& f, FILE* out) {
  char b[REG_NAME_SIZE];
  fprintf(out, "%s:\t# frame %lld\n", S(f.name), (long long)f.frameSize);
  for (u32 bi = 0; bi < f.blocks.n; bi++) {
    fprintf(out, ".Lb%u:\n", bi);
    for (MInst& m : f.blocks[bi].insts) {
      if (m.flags & MF_DBG) {
        fprintf(out, "\t# dbg var %u, location %x\n", m.sym, m.aux);
        continue;
      }
      if (m.op == OP_TABLE) {
        if (m.imm)
          fprintf(out, "\t.long\t.Lb%u\n", m.sym);
        else
          fprintf(out, "\t.long\t.Lb%u - .Lb%u\n", m.sym, m.aux);
        continue;
      }
      if (m.op == OP_ASM) {
        fprintf(out, "\tasm\t");
        const Vec<u8>& bs = (*f.asms)[m.sym].bytes;
        for (u32 j = 0; j < bs.n; j++)
          fprintf(out, "%s0x%02x", j ? ", " : "", bs[j]);
        fputc('\n', out);
        continue;
      }
      fprintf(out, "\t%s", T.opName(m.op));
      const char* sep = "\t";
      for (u32 j = 0; j < (u32)m.nd + m.nu; j++) {
        fprintf(out, "%s%s", sep, T.regName(m.r[j], b));
        if (m.indexed() && j == m.index && m.shift)
          fprintf(out, " << %u", m.shift);
        sep = ", ";
        if (j + 1 == m.nd && m.nu)
          sep = " <- ";
      }
      if (m.imm || (m.flags & (MF_FRAME | MF_INARG)))
        fprintf(out, "%s%lld%s", sep, (long long)m.imm,
                m.flags & MF_FRAME ? "[slot]" : m.flags & MF_INARG ? "[inarg]"
                                                                   : ""),
            sep = ", ";
      if (m.flags & (MF_DATA | MF_PCREL))
        fprintf(out, "%s%s", sep, S(M.globals[m.sym].name)), sep = ", ";
      switch (T.symKind(m.op)) {
      case SYM_BLOCK: fprintf(out, "%s.Lb%u", sep, m.sym); break;
      case SYM_FUNC:
        if (m.op != T.ri.tailCall || !m.nu)
          fprintf(out, "%s%s", sep, S(M.funcs[m.sym]->name));
        break;
      case SYM_DATA: fprintf(out, "%s%s", sep, S(M.globals[m.sym].name)); break;
      default: break;
      }
      fputc('\n', out);
    }
  }
  fputc('\n', out);
}

#ifdef RIVR_BACKEND_MIPS
static Target* mkMIPS() { return targetMIPS(true, false); }
static Target* mkMIPSEL() { return targetMIPS(false, false); }
static Target* mkMIPS64() { return targetMIPS(true, true); }
static Target* mkMIPS64EL() { return targetMIPS(false, true); }
static Target* mkMIPSKrnl() { return targetMIPSKrnl(true); }
static Target* mkMIPSELKrnl() { return targetMIPSKrnl(false); }
#endif

static const auto& targetRegistry() {
  static const struct {
    const char* name;
    const char* backend;
    Target* (*make)();
  } targets[] = {
#ifdef RIVR_BACKEND_RISCV
      {"rv64", "riscv", targetRV64},
      {"rv64-krnl", "riscv", targetRV64Krnl},
      {"rv32", "riscv", targetRV32},
      {"rv32-krnl", "riscv", targetRV32Krnl},
#else
      {"rv64", "riscv", nullptr},
      {"rv64-krnl", "riscv", nullptr},
      {"rv32", "riscv", nullptr},
      {"rv32-krnl", "riscv", nullptr},
#endif
#ifdef RIVR_BACKEND_ARM
      {"arm64", "arm", targetARM64},
      {"arm64-macos", "arm", targetARM64MacOS},
      {"arm64-krnl", "arm", targetARM64Krnl},
#else
      {"arm64", "arm", nullptr},
      {"arm64-macos", "arm", nullptr},
      {"arm64-krnl", "arm", nullptr},
#endif
#ifdef RIVR_BACKEND_X86
      {"x86-64", "x86", targetX86_64},
      {"x32", "x86", targetX32},
      {"x86-64-macos", "x86", targetX86_64MacOS},
      {"x86-64-krnl", "x86", targetX86_64Krnl},
      {"x86-64-windows", "x86", targetX86_64Windows},
      {"i386", "x86", targetI386},
      {"i386-krnl", "x86", targetI386Krnl},
      {"i386-windows", "x86", targetI386Windows},
      {"i386-dos", "x86", targetI386Dos},
#else
      {"x86-64", "x86", nullptr},
      {"x32", "x86", nullptr},
      {"x86-64-macos", "x86", nullptr},
      {"x86-64-krnl", "x86", nullptr},
      {"x86-64-windows", "x86", nullptr},
      {"i386", "x86", nullptr},
      {"i386-krnl", "x86", nullptr},
      {"i386-windows", "x86", nullptr},
      {"i386-dos", "x86", nullptr},
#endif
#ifdef RIVR_BACKEND_PPC
      {"ppc64", "ppc", targetPPC64},
      {"ppc64be", "ppc", targetPPC64BE},
      {"ppc64-krnl", "ppc", targetPPC64Krnl},
      {"ppc64le-krnl", "ppc", targetPPC64LEKrnl},
      {"ppc", "ppc", targetPPC32},
      {"ppc-krnl", "ppc", targetPPC32Krnl},
      {"ppc-macos", "ppc", targetPPC32MacOS},
#else
      {"ppc64", "ppc", nullptr},
      {"ppc64be", "ppc", nullptr},
      {"ppc64-krnl", "ppc", nullptr},
      {"ppc64le-krnl", "ppc", nullptr},
      {"ppc", "ppc", nullptr},
      {"ppc-krnl", "ppc", nullptr},
      {"ppc-macos", "ppc", nullptr},
#endif
#ifdef RIVR_BACKEND_IA64
      {"ia64", "ia64", targetIA64},
      {"ia64-krnl", "ia64", targetIA64Krnl},
#else
      {"ia64", "ia64", nullptr},
      {"ia64-krnl", "ia64", nullptr},
#endif
#ifdef RIVR_BACKEND_ARM32
      {"arm", "arm32", targetARM32},
      {"arm-krnl", "arm32", targetARM32Krnl},
#else
      {"arm", "arm32", nullptr},
      {"arm-krnl", "arm32", nullptr},
#endif
#ifdef RIVR_BACKEND_ALPHA
      {"alpha", "alpha", targetAlpha},
      {"alpha-krnl", "alpha", targetAlphaKrnl},
#else
      {"alpha", "alpha", nullptr},
      {"alpha-krnl", "alpha", nullptr},
#endif
#ifdef RIVR_BACKEND_MIPS
      {"mips", "mips", mkMIPS},
      {"mipsel", "mips", mkMIPSEL},
      {"mips64", "mips", mkMIPS64},
      {"mips64el", "mips", mkMIPS64EL},
      {"mips64-krnl", "mips", targetMIPS64Krnl},
      {"mips-krnl", "mips", mkMIPSKrnl},
      {"mipsel-krnl", "mips", mkMIPSELKrnl},
#else
      {"mips", "mips", nullptr},
      {"mipsel", "mips", nullptr},
      {"mips64", "mips", nullptr},
      {"mips64el", "mips", nullptr},
      {"mips64-krnl", "mips", nullptr},
      {"mips-krnl", "mips", nullptr},
      {"mipsel-krnl", "mips", nullptr},
#endif
#ifdef RIVR_BACKEND_SPARC
      {"sparc", "sparc", targetSPARC},
      {"sparc-krnl", "sparc", targetSPARCKrnl},
      {"sparc64", "sparc", targetSPARC64},
      {"sparc64-krnl", "sparc", targetSPARC64Krnl},
#else
      {"sparc", "sparc", nullptr},
      {"sparc-krnl", "sparc", nullptr},
      {"sparc64", "sparc", nullptr},
      {"sparc64-krnl", "sparc", nullptr},
#endif
#ifdef RIVR_BACKEND_M68K
      {"m68k", "m68k", targetM68K},
      {"m68k-amigaos", "m68k", targetM68KAmigaOS},
#else
      {"m68k", "m68k", nullptr},
      {"m68k-amigaos", "m68k", nullptr},
#endif
#ifdef RIVR_BACKEND_HPPA
      {"hppa", "hppa", targetHPPA},
      {"hppa-krnl", "hppa", targetHPPAKrnl},
      {"hppa64", "hppa", targetHPPA64},
      {"hppa64-krnl", "hppa", targetHPPA64Krnl},
#else
      {"hppa", "hppa", nullptr},
      {"hppa-krnl", "hppa", nullptr},
      {"hppa64", "hppa", nullptr},
      {"hppa64-krnl", "hppa", nullptr},
#endif
#ifdef RIVR_BACKEND_SH
      {"sh4", "sh", targetSH4},
#else
      {"sh4", "sh", nullptr},
#endif
#ifdef RIVR_BACKEND_I860
      {"i860", "i860", targetI860},
#else
      {"i860", "i860", nullptr},
#endif
#ifdef RIVR_BACKEND_AVR
      {"avr", "avr", targetAVR},
#else
      {"avr", "avr", nullptr},
#endif
#ifdef RIVR_BACKEND_AVR32
      {"avr32", "avr32", targetAVR32},
#else
      {"avr32", "avr32", nullptr},
#endif
#ifdef RIVR_BACKEND_BFIN
      {"bfin", "bfin", targetBFIN},
      {"bfin-krnl", "bfin", targetBFINKrnl},
#else
      {"bfin", "bfin", nullptr},
      {"bfin-krnl", "bfin", nullptr},
#endif
#ifdef RIVR_BACKEND_BPF
      {"bpf", "bpf", targetBPF},
      {"bpfel", "bpf", targetBPF},
      {"bpfeb", "bpf", targetBPFEB},
#else
      {"bpf", "bpf", nullptr},
      {"bpfel", "bpf", nullptr},
      {"bpfeb", "bpf", nullptr},
#endif
  };
  return targets;
}

void listTargets() {
  for (const auto& t : targetRegistry())
    printf("%s\t%s\t%s\n", t.name, t.backend, t.make ? "built" : "not-built");
}

const char* defaultTarget(std::string_view host) {
  for (std::string_view preferred : {host, std::string_view("rv64")})
    for (const auto& t : targetRegistry())
      if (preferred == t.name && t.make)
        return t.name;
  for (const auto& t : targetRegistry())
    if (t.make)
      return t.name;
  return nullptr;
}

Target* targetByName(std::string_view name) {
  for (const auto& t : targetRegistry())
    if (name == t.name) {
      if (!t.make)
        fatal("target '%.*s' is not built in (rebuild with BACKENDS=%s)", (int)name.size(), name.data(), t.backend);
      return t.make();
    }
  return nullptr;
}

u32 Target::regByName(std::string_view n) const {
  if (n.empty())
    return ~0u;
  char buf[REG_NAME_SIZE], vbuf[REG_NAME_SIZE];
  for (u32 r = 0; r < NPHYS; r++) {
    const char* s = const_cast<Target*>(this)->regName(r, buf);
    if (!s || !s[0])
      continue;
    snprintf(vbuf, sizeof vbuf, "v%u", r - VREG0);
    std::string_view rn(s);
    if (rn == vbuf)
      continue;
    if (rn == n)
      return r;
    if ((rn[0] == '%' || rn[0] == '$') && svSub(rn, 1) == n)
      return r;
  }
  return ~0u;
}

bool foldCmpZero(Target& t, MFunc& f, u32 flagsRes, CmpFold& cf) {
  if (!f.level)
    return false;
  bool foldedAny = false;
  Vec<u32> uses, defs;
  SchedInfo si;
  auto flagsRW = [&](const MInst& u) {
    int rw = cf.flagsRW(u);
    if (rw >= 0)
      return (u32)rw;
    si = SchedInfo{};
    t.schedInfo(u, si);
    bool w = u.op == OP_ASM || cf.endsFlags(u.op) || hasSchedRes(si.defs, flagsRes);
    return (u32)hasSchedRes(si.uses, flagsRes) | (u32)w << 1;
  };
  auto writes = [&](const MInst& p, u32 r0, u32 r1) {
    uses.clear();
    defs.clear();
    bool hit = false;
    t.operands(p, uses, defs, hit);
    for (u32 d : defs)
      hit |= d == r0 || d == r1;
    return hit;
  };
  u32 nb = f.blocks.n;
  Vec<i32> pred, endAt;  // the only predecessor, -1 none, -2 several; its compare in ends
  Vec<MInst> ends;
  if (cf.liveIn) {
    pred.assign(nb, -1);
    endAt.assign(nb, -1);
    for (u32 b = 0; b < nb; b++)
      for (u32 s : f.blocks[b].succs)
        pred[s] = pred[s] == -1 || pred[s] == (i32)b ? (i32)b : -2;
  }
  for (u32 b = 0; b < nb; b++) {
    MBlock& mb = f.blocks[b];
    bool liveOut = false, any = false;
    MInst held;  // the compare whose flags hold
    bool holds = cf.liveIn && b && !mb.isEhPad && pred[b] >= 0 && endAt[(u32)pred[b]] >= 0;
    if (holds)
      held = ends[(u32)endAt[(u32)pred[b]]];
    for (u32 s : mb.succs)
      liveOut |= cf.liveIn && (*cf.liveIn)[s];
    Vec<u8> kill;
    kill.assign(mb.insts.n, 0);
    // the conditions of the users of the compare at k for swapped operands
    auto swapUsers = [&](u32 k, bool set) {
      for (u32 j = k + 1; j < mb.insts.n; j++) {
        MInst& u = mb.insts[j];
        u32 rw = u.flags & MF_DBG ? 0 : flagsRW(u);
        if ((rw & 1) && !cf.swapUse(u, set))
          return false;
        if (rw & 2)
          return true;
      }
      return !liveOut;
    };
    for (u32 k = 0; k < mb.insts.n; k++) {
      const MInst& m = mb.insts[k];
      if (m.flags & MF_DBG)
        continue;
      cf.r0 = cf.r1 = ~0u;
      if (!cf.isCmp(mb, k, cf.r0, cf.r1)) {
        holds = holds && !cf.isBarrier(m.op) && !(flagsRW(m) & 2) && !writes(m, held.r[0], held.nu == 2 ? held.r[1] : ~0u);
        continue;
      }
      if (holds && held.op == m.op && held.aux == m.aux && held.nu == m.nu && held.imm == m.imm && held.sym == m.sym) {
        bool same = held.r[0] == m.r[0] && (m.nu < 2 || held.r[1] == m.r[1]);
        if (!same && m.nu == 2 && held.r[0] == m.r[1] && held.r[1] == m.r[0] && swapUsers(k, false))
          same = swapUsers(k, true);
        if (same) {
          kill[k] = 1;
          any = true;
          continue;
        }
      }
      held = m;
      holds = true;
      cf.allEqNe = cf.allSignedOrEq = true;
      bool ended = false;
      for (u32 j = k + 1; cf.scanUses && !ended && j < mb.insts.n; j++) {
        const MInst& u = mb.insts[j];
        if (u.flags & MF_DBG)
          continue;
        u32 rw = flagsRW(u);
        if (rw & 1) {
          u8 c = cf.condUse(u);
          cf.allEqNe &= c == CU_EQNE;
          cf.allSignedOrEq &= c != CU_OTHER;
        }
        ended = rw & 2;
      }
      if (liveOut && !ended)
        cf.allEqNe = cf.allSignedOrEq = false;
      for (u32 j = k; j-- > 0;) {
        MInst& p = mb.insts[j];
        if (kill[j] || (p.flags & MF_DBG))
          continue;
        if (p.op == OP_ASM || cf.isBarrier(p.op))
          break;
        u32 rw = flagsRW(p);
        if ((rw & 1) && !cf.setsAlways)
          break;
        int rc = cf.tryFold(mb, kill, j, k, rw & 2);
        if (rc > 0) {
          kill[k] = 1;
          any = true;
          holds = false;
        }
        if (rc || writes(p, cf.r0, cf.r1))
          break;
      }
    }
    // where a side jump goes, what follows it has not run
    if (holds && cf.liveIn && sideJump(t, mb.insts) == mb.insts.n) {
      endAt[b] = (i32)ends.n;
      ends.push(held);
    }
    if (any) {
      foldedAny = true;
      u32 w = 0;
      for (u32 k = 0; k < mb.insts.n; k++)
        if (!kill[k])
          mb.insts[w++] = mb.insts[k];
      mb.insts.n = w;
    }
  }
  return foldedAny;
}

static MInst spillInst(const SpillForm& s, u32 reg, u32 slot, bool load) {
  MInst m = load ? mI(s.ld, reg, s.base, s.imm) : mS(s.st, s.base, reg, s.imm);
  m.base = load;
  if (s.base == SpillForm::NOBASE) {
    m.r[0] = reg;
    m.r[1] = 0;
    m.nd = load;
    m.nu = !load;
    m.base = 0;
  }
  m.aux = s.aux;
  m.flags = (u16)(MF_FRAME | MF_SPILL | s.flags);
  m.sym = slot;
  return m;
}
MInst Target::spillLoad(u32 reg, u32 slot, u8 cls) { return spillInst(spillForm(reg, cls), reg, slot, true); }
MInst Target::spillStore(u32 reg, u32 slot, u8 cls) { return spillInst(spillForm(reg, cls), reg, slot, false); }

bool Target::applySched(const MInst& m, SchedInfo& s, u16 e, bool checkData) {
  if (!e)
    return false;
  s.cls = (u8)(e & 31);
  bool ld = (e >> 5) & 1, st = (e >> 6) & 1;
  if (ld || st) {
    s.load = ld;
    s.store = st;
    u32 sc = (e >> 7) & 7;
    s.bytes = sc ? (u8)(1u << (sc - 1)) : 0;
    i8 base = st && !ld ? 0 : 1;
    if (checkData && (m.flags & MF_DATA))
      base = -1;
    if (base >= 0 && base < m.nd + m.nu) {
      s.base = base;
      s.addr = (u8)(1 << base | (m.index ? 1 << m.index : 0));
    } else if (m.indexed()) {
      s.addr = (u8)(1 << m.index);
    }
  }
  u32 um = (e >> 10) & 7, dm = (e >> 13) & 7;
  for (u32 k = 0; k < 3; k++) {
    if (um >> k & 1)
      s.uses.push(RES0 + k);
    if (dm >> k & 1)
      s.defs.push(RES0 + k);
  }
  return true;
}

// Branch islands: a direct call that reaches only T.callReach bytes (PA-RISC
// 1.1: 256 KB) goes through a stub between two functions where its callee
// is, or may come, farther away, as a linker's long branch stubs between
// sections. After each function the calls of functions not emitted yet or
// out of reach wait (o.farWait); before the first of them is half the reach
// behind, an island takes a stub per callee and the calls go there. A
// function and an island have to fit in the other half; a longer function
// calls by address and has the waiting calls' island before it (now).
void callIslands(Target& T, Obj& o, bool last, bool now) {
  if (!T.callReach || T.object)
    return;
  Vec<u32>& farWait = o.farWait;
  for (; o.farSeen < o.relocs.n; o.farSeen++)
    if (o.relocs[o.farSeen].skind == RS_FUNC && T.nearCall(o.relocs[o.farSeen]))
      farWait.push(o.farSeen);
  u32 w = 0;
  for (u32 k : farWait) {
    const Reloc& r = o.relocs[k];
    const ObjFunc& g = o.funcs[r.sym];
    u32 d = g.off > r.off ? g.off - r.off : r.off - g.off;
    if (g.emitted ? d > T.callReach : !last)
      farWait[w++] = k;
  }
  farWait.n = w;
  if (!w || (!last && !now && o.text.n - o.relocs[farWait[0]].off <= T.callReach / 2))
    return;
  msort(farWait, [&](u32 a, u32 b) { return o.relocs[a].sym < o.relocs[b].sym; });
  u32 stub = 0;
  for (u32 j = 0; j < farWait.n; j++) {
    Reloc r = o.relocs[farWait[j]];
    if (!j || r.sym != o.relocs[farWait[j - 1]].sym) {
      stub = o.text.n;
      T.emitCallStub(o, r.sym);
    }
    r.skind = RS_TEXT;
    r.sym = stub;
    o.relocs[farWait[j]] = r;
  }
  o.farSeen = o.relocs.n;
  farWait.clear();
}
