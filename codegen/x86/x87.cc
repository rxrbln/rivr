// rivr - i386 x87 stackifier
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// The register allocator assigns x87 values to the virtual registers
// FP0-FP6 like any other class; this pass turns them into stack code, the
// method of LLVM's X86FloatingPoint pass (lib/Target/X86/X86FloatingPoint.
// cpp): per instruction the operands are brought to the top with fxch or
// copied with fld st(i), results are pushed, values die where liveness
// ends them (fstp st(i) removes one below the top). Blocks joined by edges
// form bundles (the connected components of block entries and exits,
// LLVM's EdgeBundles) that share one fixed stack order for the registers
// live into any of their blocks; the first block to leave or enter a
// bundle fixes it, the others shuffle to it before their terminators
// (missing registers get a dummy 0, dead ones are popped). Calls and
// returns see an empty stack, a float result in st(0) only.
#include "x86.h"

namespace x86 {

namespace {

u8 bit(u32 r) { return (u8)(1u << (r - FP0)); }

struct Stackifier {
  X86& T;
  MFunc& f;
  u32 nb;
  Vec<u8> liveIn, liveOut;
  Vec<u32> parent;  // union-find over block entries 2b and exits 2b + 1
  struct Bundle {
    u8 mask = 0;
    bool fixed = false;
    Vec<u32> order;
  };  // order bottom first
  Vec<Bundle> bundles;
  Vec<u32> stk;  // the stack, bottom first: st(0) is stk.back()
  Vec<MInst>* out = nullptr;
  MInst at;  // source position of the code being emitted
  Vec<u32> uses, defs;

  Stackifier(X86& t, MFunc& fn) : T(t), f(fn), nb(fn.blocks.n) {}

  u32 find(u32 x) {
    while (parent[x] != x)
      x = parent[x] = parent[parent[x]];
    return x;
  }
  void fpOperands(const MInst& m, u8& u, u8& d) {
    uses.clear();
    defs.clear();
    bool clob;
    T.operands(m, uses, defs, clob);
    u = d = 0;
    for (u32 r : uses)
      if (isX87(r))
        u |= bit(r);
    for (u32 r : defs)
      if (isX87(r))
        d |= bit(r);
  }

  void liveness() {
    liveIn.resize(nb);
    liveOut.resize(nb);
    liveIn.fill(0);
    liveOut.fill(0);
    Vec<u8> gen, kill;
    gen.resize(nb);
    kill.resize(nb);
    for (u32 b = 0; b < nb; b++) {
      u8 g = 0, k = 0;
      for (MInst& m : f.blocks[b].insts) {
        if (m.flags & MF_DBG)
          continue;
        u8 u, d;
        fpOperands(m, u, d);
        g |= u & ~k;
        k |= d;
      }
      gen[b] = g;
      kill[b] = k;
    }
    for (bool changed = true; changed;) {
      changed = false;
      for (u32 b = nb; b-- > 0;) {
        u8 o = 0;
        for (u32 s : f.blocks[b].succs)
          o |= liveIn[s];
        u8 i = gen[b] | (o & ~kill[b]);
        if (o != liveOut[b] || i != liveIn[b]) {
          liveOut[b] = o;
          liveIn[b] = i;
          changed = true;
        }
      }
    }
    parent.resize(2 * nb);
    for (u32 k = 0; k < 2 * nb; k++)
      parent[k] = k;
    for (u32 b = 0; b < nb; b++)
      for (u32 s : f.blocks[b].succs)
        parent[find(2 * b + 1)] = find(2 * s);
    bundles.resize(2 * nb);
    for (u32 b = 0; b < nb; b++)
      bundles[find(2 * b)].mask |= liveIn[b];
  }

  // --- stack operations, emitted before the instruction being translated ---
  i32 pos(u32 r) {
    for (u32 k = 0; k < stk.n; k++)
      if (stk[k] == r)
        return (i32)(stk.n - 1 - k);
    return -1;
  }
  // after MMX instructions (dirty) the x87 needs emms (femms with 3DNow!)
  bool dirty = false;
  Vec<u8> dirtyIn;
  static bool mmxOp(const MInst& m) { return (m.flags & MF_TGT) && m.op != EMMS && m.op != FEMMS; }
  static bool emms(const MInst& m) { return m.op == EMMS || m.op == FEMMS; }
  void op(u16 o, u32 aux = 0, i64 imm = 0) {
    MInst m;
    m.op = o;
    m.aux = aux;
    m.imm = imm;
    m.line = at.line;
    m.file = at.file;
    m.site = at.site;
    out->push(m);
  }
  void clean() {
    if (dirty)
      op(T.ext & EXT_3DNOW ? FEMMS : EMMS);
    dirty = false;
  }
  void raw(u32 bytes, u32 i = 0) {
    clean();
    op(XSTK, bytes, i);
  }
  void push(u32 r) {
    if (stk.n >= X87_DEPTH || (r != ~0u && pos(r) >= 0))
      fatal("internal: x87 stack overflow or fp%u twice in '%s'", r - FP0, S(f.name));
    stk.push(r);
  }
  void toTop(u32 r) {
    i32 i = pos(r);
    if (i < 0)
      fatal("internal: x87 register fp%u not on the stack in '%s'", r - FP0, S(f.name));
    if (!i)
      return;
    raw(0xD9C8, (u32)i);  // fxch st(i)
    std::swap(stk[stk.n - 1], stk[stk.n - 1 - (u32)i]);
  }
  // fstp st(i): st(i) = st(0), pop
  void drop(u32 r) {
    i32 i = pos(r);
    raw(0xDDD8, (u32)i);
    stk[stk.n - 1 - (u32)i] = stk.back();
    stk.pop();
  }
  void dup(u32 r, u32 d) {
    raw(0xD9C0, (u32)pos(r));  // fld st(i)
    push(d);
  }
  void rename(u32 from, u32 to) { stk[stk.n - 1 - (u32)pos(from)] = to; }
  u8 onStack() {
    u8 m = 0;
    for (u32 r : stk)
      m |= bit(r);
    return m;
  }
  // exactly the registers of mask live: dead ones renamed to missing ones
  // (no code), popped, or missing ones loaded as 0 (LLVM's adjustLiveRegs)
  void adjust(u8 mask) {
    u8 kill = onStack() & ~mask, def = mask & ~onStack();
    while (kill && def) {
      u32 k = FP0 + __builtin_ctz(kill), d = FP0 + __builtin_ctz(def);
      rename(k, d);
      kill &= kill - 1;
      def &= def - 1;
    }
    while (kill) {
      // the top first, it needs no store into a lower slot
      u32 k = kill & bit(stk.back()) ? stk.back() : FP0 + __builtin_ctz(kill);
      drop(k);
      kill &= ~bit(k);
    }
    for (; def; def &= def - 1) {
      raw(0xD9EE);  // fldz
      push(FP0 + __builtin_ctz(def));
    }
  }
  // the stack in the fixed order (LLVM's shuffleStackTop): from the bottom
  // up each position gets its register by two exchanges through st(0)
  void shuffle(const Vec<u32>& order) {
    for (u32 k = 0; k < order.n; k++) {
      u32 want = order[k], old = stk[k];
      if (want == old)
        continue;
      toTop(want);
      if (k != stk.n - 1)
        toTop(old);
    }
  }

  void finishBlock(u32 b) {
    if (!f.blocks[b].succs.n)
      return;
    Bundle& B = bundles[find(2 * b + 1)];
    adjust(B.mask);
    if (!B.mask)
      return;
    if (B.fixed) {
      shuffle(B.order);
      return;
    }
    B.fixed = true;
    for (u32 r : stk)
      B.order.push(r);
  }

  // the memory operand of x87 load or store m as an XMEM instruction
  MInst memOp(const MInst& m, u32 opc, u32 digit) {
    MInst x = m;
    x.op = XMEM;
    x.aux = opc | digit << 8;
    x.nd = 0;
    x.cfi = 0;
    // drop the x87 registers: the load's def, the store's value, the
    // operation's def and operand (before the address)
    u32 skip = m.op == XLD || (m.flags & MF_DATA) ? 0 : 1, nx = m.op == XOPM ? 2 : 1;
    if (m.op == XOPM)
      skip = 0;
    u32 n = m.nd + m.nu, k = 0;
    for (u32 j = 0; j < n; j++)
      if (j < skip || j >= skip + nx)
        x.r[k++] = m.r[j];
    x.nu = (u8)k;
    if (m.index) {
      x.index = (u8)(m.index - (skip < m.index ? nx : 0));
      x.base = (u8)(m.base - (skip < m.base ? nx : 0));
    }
    return x;
  }
  void emitMem(const MInst& m, u32 opc, u32 digit) {
    clean();
    out->push(memOp(m, opc, digit));
  }

  // the x87 forms: load and store opcode, digit by XKind; arithmetic
  // st(0) = st(0) op st(i), st(i) = st(i) op st(0) with pop, and their
  // reversed forms for sub and div (Intel SDM vol. 2, FADD, FSUB, FDIV)
  static void loadForm(u32 k, u32& opc, u32& dg) {
    static const u8 o[] = {0xD9, 0xDD, 0xDF, 0xDB, 0xDF, 0xDB}, d[] = {0, 0, 0, 0, 5, 5};
    opc = o[k];
    dg = d[k];
  }
  static void storeForm(u32 k, bool pop, u32& opc, u32& dg) {
    static const u8 o[] = {0xD9, 0xDD, 0xDF, 0xDB, 0xDF, 0xDB}, d[] = {2, 2, 2, 2, 6, 6};
    opc = o[k];
    dg = d[k] + (pop ? 1 : 0);
  }
  // st(0) = st(0) op st(i) (rev: st(i) op st(0)), D8 /r
  static u32 opTop(u32 a, bool rev) {
    static const u16 f[] = {0xD8C0, 0xD8C8, 0xD8E0, 0xD8F0}, r[] = {0xD8C0, 0xD8C8, 0xD8E8, 0xD8F8};
    return rev ? r[a] : f[a];
  }
  // st(i) = st(i) op st(0) and pop (rev: st(0) op st(i)), DE /r
  static u32 opPop(u32 a, bool rev) {
    static const u16 f[] = {0xDEC0, 0xDEC8, 0xDEE8, 0xDEF8}, r[] = {0xDEC0, 0xDEC8, 0xDEE0, 0xDEF0};
    return rev ? r[a] : f[a];
  }

  void inst(MInst& m, u8 after) {
    if (mmxOp(m) || emms(m)) {
      if (stk.n)
        fatal("internal: x87 values live across MMX code in '%s'", S(f.name));
      out->push(m);
      dirty = mmxOp(m);
      return;
    }
    u8 u, d;
    fpOperands(m, u, d);
    auto dead = [&](u32 r) { return !(after & bit(r)); };
    // an operand dies here, also where the result takes its register
    auto kill = [&](u32 r) { return dead(r) || (d & bit(r)); };
    switch (m.op) {
    case XLD: {
      u32 opc, dg;
      loadForm(m.aux & 7, opc, dg);
      emitMem(m, opc, dg);
      push(m.r[0]);
      break;
    }
    case XCONST:
      raw(m.imm ? 0xD9E8 : 0xD9EE);
      push(m.r[0]);
      break;
    case XST: {
      u32 s = m.r[(m.flags & MF_DATA) ? 0 : 1], k = m.aux & 7, opc, dg;
      bool pop = kill(s);
      // 64-bit integers and 80-bit floats have only the popping store
      if ((k == XK_I64 || k == XK_F80) && !pop) {
        dup(s, ~0u);
        pop = true;
      } else
        toTop(s);
      storeForm(k, pop, opc, dg);
      emitMem(m, opc, dg);
      if (pop)
        stk.pop();
      break;
    }
    case P_XMV: {
      u32 dd = m.r[0], s = m.r[1];
      if (dd == s)
        break;
      if (kill(s))
        rename(s, dd);
      else
        dup(s, dd);
      break;
    }
    // st(0) = st(0) op mem: D8 (f32), DC (f64) /0 add, /1 mul, /4 sub,
    // /5 subr, /6 div, /7 divr
    case XOPM: {
      u32 dd = m.r[0], a = m.r[1], o = m.aux & 7, rev = m.aux & XA_REV ? 1 : 0;
      static const u8 dg[] = {0, 1, 4, 6};
      if (kill(a)) {
        toTop(a);
        rename(a, dd);
      } else
        dup(a, dd);
      emitMem(m, (m.aux >> 4 & 7) == XK_F32 ? 0xD8 : 0xDC, dg[o] + (o >= XA_SUB ? rev : 0));
      break;
    }
    case XUN: {
      u32 dd = m.r[0], a = m.r[1];
      static const u16 ops[] = {0xD9E0, 0xD9E1, 0xD9FA};
      if (kill(a)) {
        toTop(a);
        rename(a, dd);
      } else
        dup(a, dd);
      raw(ops[m.aux]);
      break;
    }
    case XOP: {
      u32 dd = m.r[0], a = m.r[1], b = m.r[2], op = m.aux;
      if (a == b) {
        if (kill(a)) {
          toTop(a);
          rename(a, dd);
        } else
          dup(a, dd);
        raw(opTop(op, false), 0);
        break;
      }
      bool ka = kill(a), kb = kill(b);
      if (ka && kb) {
        // the result replaces the one not on top, the top popped
        if (pos(b) == 0) {
          raw(opPop(op, false), (u32)pos(a));
          stk.pop();
          rename(a, dd);
        } else {
          toTop(a);
          raw(opPop(op, true), (u32)pos(b));
          stk.pop();
          rename(b, dd);
        }
      } else if (ka) {
        toTop(a);
        raw(opTop(op, false), (u32)pos(b));
        rename(a, dd);
      } else if (kb) {
        toTop(b);
        raw(opTop(op, true), (u32)pos(a));
        rename(b, dd);
      } else {
        dup(a, dd);
        raw(opTop(op, false), (u32)pos(b));
      }
      break;
    }
    // st(0) = a against st(i) = b; fucomi sets the flags itself, fucom's
    // condition codes go to ax by fnstsw before a pop leaves them undefined
    case XCMP: {
      u32 a = m.r[0], b = m.r[1];
      toTop(a);
      bool ka = kill(a), kb = kill(b) && a != b;
      if (m.aux) {
        raw(ka ? 0xDFE8 : 0xDBE8, (u32)pos(b));
        if (ka)
          stk.pop();
      } else if (ka && kb && pos(b) == 1) {
        raw(0xDAE9);  // fucompp
        stk.pop();
        stk.pop();
        kb = false;
      } else {
        raw(ka ? 0xDDE8 : 0xDDE0, (u32)pos(b));
        if (ka)
          stk.pop();
      }
      if (!m.aux) {
        MInst s;
        s.op = FNSTSW;
        s.nd = 1;
        s.r[0] = RAX;
        s.line = at.line;
        s.file = at.file;
        s.site = at.site;
        out->push(s);
      }
      if (kb)
        drop(b);
      break;
    }
    default:
      if (u || (d & ~bit(FP0)) || ((d & bit(FP0)) && m.op != P_CALL && m.op != P_CALLR))
        fatal("internal: unexpected x87 operands of '%s'", T.opName(m.op));
      if (m.op == P_CALL || m.op == P_CALLR) {
        if (stk.n)
          fatal("internal: x87 values live across a call in '%s'", S(f.name));
        out->push(m);
        if (d)
          push(FP0);
      } else {
        out->push(m);
      }
      break;
    }
    // dead results and operands leave the stack
    for (u32 k = 0; k < stk.n;)
      if (dead(stk[k]))
        drop(stk[k]);
      else
        k++;
  }

  void block(u32 b, Vec<u8>& done) {
    done[b] = 1;
    MBlock& mb = f.blocks[b];
    Bundle& B = bundles[find(2 * b)];
    stk.clear();
    if (B.mask && !B.fixed) {
      B.fixed = true;
      for (u8 m = B.mask; m; m &= m - 1)
        B.order.push(FP0 + __builtin_ctz(m));
    }
    for (u32 r : B.order)
      stk.push(r);
    Vec<MInst> res;
    out = &res;
    at = mb.insts.n ? mb.insts[0] : MInst();
    dirty = dirtyIn[b];
    adjust(liveIn[b]);
    // liveness after each instruction, backwards from the exit
    Vec<u8> after;
    after.resize(mb.insts.n);
    u8 live = liveOut[b];
    for (u32 k = mb.insts.n; k-- > 0;) {
      MInst& m = mb.insts[k];
      after[k] = live;
      if (m.flags & MF_DBG)
        continue;
      u8 u, d;
      fpOperands(m, u, d);
      live = (live & ~d) | u;
    }
    bool finished = false;
    for (u32 k = 0; k < mb.insts.n; k++) {
      MInst& m = mb.insts[k];
      at = m;
      if (m.flags & MF_DBG) {
        // values in x87 registers have no fixed place: unavailable
        for (u32 p = 0; p < dbgPieces(m); p++)
          if (dbgKind(m, p) == DK_REG && isX87(m.r[p]))
            setDbgKind(m, p, DK_NONE);
        res.push(m);
        continue;
      }
      if (!finished && (m.op == JCC || m.op == P_J || m.op == JMPR || m.op == JMPT)) {
        finishBlock(b);
        finished = true;
      }
      if (finished) {
        res.push(m);
        continue;
      }
      if (m.op == P_RET) {
        adjust(m.aux & RET_X87 ? bit(FP0) : 0);
        res.push(m);
        continue;
      }
      inst(m, after[k]);
    }
    if (!finished)
      finishBlock(b);
    mb.insts = std::move(res);
  }

  // the blocks MMX code may reach without emms or x87 code since
  void mmxState() {
    dirtyIn.resize(nb);
    dirtyIn.fill(0);
    Vec<u8> out;
    out.resize(nb);
    out.fill(0);
    for (bool changed = true; changed;) {
      changed = false;
      for (u32 b = 0; b < nb; b++) {
        u8 s = dirtyIn[b];
        for (MInst& m : f.blocks[b].insts) {
          if (m.flags & MF_DBG)
            continue;
          u8 u, d;
          if (mmxOp(m))
            s = 1;
          else if (emms(m))
            s = 0;
          else if (fpOperands(m, u, d), u | d)
            s = 0;
        }
        if (s != out[b]) {
          out[b] = s;
          changed = true;
        }
        for (u32 x : f.blocks[b].succs)
          if (s && !dirtyIn[x]) {
            dirtyIn[x] = 1;
            changed = true;
          }
      }
    }
  }

  void run() {
    liveness();
    mmxState();
    Vec<u8> done;
    done.resize(nb);
    done.fill(0);
    // depth first, so a block's bundle is mostly fixed by a predecessor
    Vec<std::pair<u32, u32>> st;
    if (nb)
      st.push(std::make_pair(0u, 0u));
    if (nb)
      block(0, done);
    while (st.n) {
      auto& top = st.back();
      MBlock& mb = f.blocks[top.first];
      if (top.second < mb.succs.n) {
        u32 s = mb.succs[top.second++];
        if (!done[s]) {
          block(s, done);
          st.push(std::make_pair(s, 0u));
        }
      } else {
        st.pop();
      }
    }
    for (u32 b = 0; b < nb; b++)
      if (!done[b])
        block(b, done);
  }
};

}  // namespace

void X86::stackify(MFunc& f) {
  bool any = false;
  for (MBlock& b : f.blocks)
    for (MInst& m : b.insts) {
      if (m.flags & MF_DBG)
        continue;
      for (u32 j = 0; j < (u32)m.nd + m.nu; j++)
        any |= isX87(m.r[j]);
      any |= m.op == P_CALL && (m.aux & RET_X87);
    }
  if (!any)
    return;
  Stackifier s(*this, f);
  s.run();
}

}  // namespace x86
