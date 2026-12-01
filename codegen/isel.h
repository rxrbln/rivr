// rivr - target independent instruction selection driver
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/target.h"

// Walks the SSA IR block by block. Phis become a copy from a per-phi
// temporary at block start; predecessors write the temporary before
// their terminator, which avoids the lost copy and swap problems.
struct ISel {
  IRModule& M;
  IRFunc& f;
  MFunc& mf;
  Vec<u32> vr, ptmp;
  Vec<u8> folded;    // compares merged into their conditional branch
  Vec<u32> tables;   // by block: the block of its jump table's entries
  MBlock* cb = nullptr;

  ISel(IRModule& m, IRFunc& fn, MFunc& out) : M(m), f(fn), mf(out) {}
  virtual ~ISel() {}

  u32 newV(u8 cls = RC_INT) { return mf.newVreg(cls); }
  u32 line = 0;
  u32 file = 0;
  u32 site = 0;
  void put(MInst m) { m.line = line; m.file = file; m.site = site; cb->insts.push(m); }
  // the register class of a value; vectors in RC_VEC unless the target
  // keeps them in its integer or float registers (IA-64)
  virtual u8 cls(Inst* i) { return isVecTy(i->ty) ? RC_VEC : isFloatTy(i->ty) ? RC_FP : RC_INT; }
  u32 v(Inst* i) { if (!vr[i->id]) vr[i->id] = newV(cls(i)); return vr[i->id]; }
  // the calling convention's location of a parameter word (comp/abi.cc)
  const ArgLoc& paramLoc(Inst* arg) { return f.abi.locs[f.abi.locFirst[(u32)arg->imm] + (arg->aux == 2)]; }
  // the signature of a direct or indirect (target args[0]) call
  const CallSig& callSig(Inst* call) { return call->op == Op::CallInd ? M.sigs[(u32)call->imm] : M.funcs[(u32)call->imm]->abi; }
  u32 tmp(Inst* phi) { if (!ptmp[phi->id]) ptmp[phi->id] = newV(cls(phi)); return ptmp[phi->id]; }
  static bool isC(Inst* i) { return i->op == Op::Const; }

  // --- addresses: base (a value or a stack slot) + (index << shift) + disp ---
  struct Addr { Inst* base = nullptr; i32 slot = -1; Inst* index = nullptr; u32 shift = 0; i64 disp = 0; };

  // what the target's loads and stores of size bytes take: index shifts
  // (bit s for index << s, 0 for no indexed mode), whether a displacement
  // or a stack slot base goes with an index, and which displacements fit
  virtual u32 indexShifts(u32 size) { return 0; }
  virtual bool indexDisp() { return false; }
  virtual bool dispOk(i64 d) { return true; }

  // x only feeds addresses: additions, and memory accesses at x (debug
  // markers aside); else x is computed anyway, and folding its constant
  // into a displacement would keep its operand live as well
  static bool onlyAddresses(Inst* x) {
    for (Inst* u : x->users) {
      if (u->op == Op::DbgValue || u->op == Op::Add) continue;
      bool mem = u->op == Op::Load || u->op == Op::VLoad || u->op == Op::Store || u->op == Op::VStore;
      if (!mem || u->args[0] != x || (u->args.n > 1 && u->args[1] == x)) return false;
    }
    return true;
  }
  // constant terms of an add chain go to d while they fit; below the top
  // (the value an address or lea computes) only of sums nothing else needs
  Inst* peel(Inst* a, i64& d, bool top = false) {
    while (a->op == Op::Add && isC(a->args[1]) && (top || onlyAddresses(a)) && dispOk(d + a->args[1]->imm)) {
      top = false;
      d += a->args[1]->imm;
      a = a->args[0];
    }
    return a;
  }
  // the address a as the target can encode it, for an access of size bytes
  // an instruction a user absorbs (AArch64 madd), without a register of
  // its own, so no address takes it as the index
  virtual bool absorbed(Inst*) { return false; }
  Addr address(Inst* a, u32 size) {
    Addr r;
    a = peel(a, r.disp, true);
    if (a->op == Op::Slot) { r.slot = (i32)a->imm; return r; }
    r.base = a;
    u32 shifts = indexShifts(size);
    if (!shifts || a->op != Op::Add) return r;
    // a sum with a constant left whole (needed elsewhere) is the base
    if (isC(a->args[1]) && dispOk(r.disp + a->args[1]->imm)) return r;
    for (u32 k = 0; k < 2; k++) {
      // a shifted operand is the index, a slot only a base
      Inst* x = a->args[k], *b = a->args[1 - k];
      u32 s = 0;
      if (x->op == Op::Shl && isC(x->args[1]) && (u64)x->args[1]->imm < 32) { s = (u32)x->args[1]->imm; x = x->args[0]; }
      else if (!k && a->args[1]->op == Op::Shl) continue;
      // an unsupported shift stays an instruction, its result the index
      if (!(shifts >> s & 1)) {
        if (!(shifts & 1)) continue;
        x = a->args[k];
        s = 0;
      }
      if (x->op == Op::Slot) continue;
      i64 d = r.disp;
      // (j + c) << s is j << s plus c << s, unless j + c is computed anyway
      // (an induction variable's next value): then j would stay live too
      if (x->op == Op::Add && isC(x->args[1]) && onlyAddresses(x) && dispOk(d + (i64)((u64)x->args[1]->imm << s))) {
        d += (i64)((u64)x->args[1]->imm << s);
        x = x->args[0];
      }
      if (absorbed(x)) continue;
      b = peel(b, d);
      // without displacements a slot base becomes a register, sp + offset
      bool slot = b->op == Op::Slot && indexDisp();
      if (d && !indexDisp()) continue;
      r.base = slot ? nullptr : b;
      r.slot = slot ? (i32)b->imm : -1;
      r.index = x;
      r.shift = s;
      r.disp = d;
      return r;
    }
    return r;
  }

  // 32-bit ALU forms of 64-bit targets: ext32 is the extension they produce
  // (ZExt, SExt, or Const for none); w32 turns an instruction defining the
  // result into its 32-bit form, a leading copy may stay as it is
  virtual Op ext32() { return Op::Const; }
  virtual bool w32(MInst& m, bool last) { return false; }
  // whether 32-bit forms are shorter (x86-64: no REX.W), so a value whose
  // users read only its low 32 bits is computed in them
  virtual bool short32() { return false; }
  virtual bool copy32(MInst&) { return false; }  // a copy in its 32-bit form
  // i's instructions from 'from' on in their 32-bit forms when each one
  // defining its vreg has one and no other reads it
  void narrow32(Inst* i, u32 from, bool fits) {
    if (i->id >= vr.n || !vr[i->id]) return;
    u32 r = vr[i->id], n = cb->insts.n;
    bool any = false;
    for (u32 k = from; k < n; k++) {
      MInst& m = cb->insts[k];
      if (m.flags & MF_DBG) continue;
      bool def = m.nd && m.r[0] == r, use = false;
      for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++) use |= m.r[j] == r;
      if (!def) { if (use) return; continue; }
      bool last = true;
      for (u32 j = k + 1; j < n; j++) if (cb->insts[j].nd && cb->insts[j].r[0] == r) last = false;
      MInst c = m;
      if (!(fits && copy32(c)) && !w32(c, last)) return;
      any |= c.aux != m.aux || c.op != m.op;
    }
    if (!any) return;
    for (u32 k = from; k < n; k++) {
      MInst& m = cb->insts[k];
      if ((m.flags & MF_DBG) || !m.nd || m.r[0] != r) continue;
      bool last = true;
      for (u32 j = k + 1; j < n; j++) if (cb->insts[j].nd && cb->insts[j].r[0] == r) last = false;
      // a copy before a two-address operation (its low half is enough), or
      // of a value that fits
      if (!((fits || !last) && copy32(m))) w32(m, last);
    }
  }

  // the 32-bit extension that is the only user of i, if i has a 32-bit form
  Inst* fuse32(Inst* i) {
    if (ext32() == Op::Const || M.wordBits != 64 || i->ty != IT_W) return nullptr;
    switch (i->op) {
    case Op::Add: case Op::Sub: case Op::Mul: case Op::Neg: case Op::Not:
    case Op::And: case Op::Or: case Op::Xor:
      break;
    // a 32-bit shift takes its count modulo 32
    case Op::Shl: if (isC(i->args[1]) && (u64)i->args[1]->imm < 32) break; return nullptr;
    default: return nullptr;
    }
    Inst* x = nullptr;
    for (Inst* u : i->users) {
      if (u->op == Op::DbgValue) continue;
      if (x) return nullptr;
      x = u;
    }
    return x && x->op == ext32() && x->imm == 32 && x->bb == i->bb ? x : nullptr;
  }

  virtual void entry() = 0;                    // start of the entry block
  virtual void copyTo(u32 dst, Inst* a) = 0;   // dst = value of a
  virtual void inst(Inst* i) = 0;              // includes terminators
  // a condition its branch computes itself (compares; targets add theirs)
  virtual bool foldsBranch(Inst* c) { return isCmp(c->op); }
  // a condition its select computes itself (targets with select instructions)
  virtual bool foldsSelect(Inst*) { return false; }
  static u32 realUsers(Inst* x) {
    u32 n = 0;
    for (Inst* u : x->users) n += u->op != Op::DbgValue;
    return n;
  }
  // a condition of its block that each of its selects and its branch
  // compute again themselves
  bool foldable(Inst* c, Block* b) {
    if (c->bb != b) return false;
    for (Inst* u : c->users) {
      if (u->op == Op::DbgValue) continue;
      if (u->bb != b) return false;
      if (u->op == Op::CondBr ? !foldsBranch(c)
          : u->op != Op::Select || u->args[1] == c || u->args[2] == c || !foldsSelect(c))
        return false;
    }
    return true;
  }
  // the first user that is not a debug marker
  static Inst* realUser(Inst* x) {
    for (Inst* u : x->users)
      if (u->op != Op::DbgValue) return u;
    return nullptr;
  }

  // the block of b's jump table, its entries the successors' offsets
  u32 table(Block* b) {
    u32 t = tables[b->id];
    MBlock& tb = mf.blocks[t];
    if (!tb.insts.n)
      for (Block* s : b->succs) {
        MInst m;
        m.op = OP_TABLE;
        m.sym = s->id;
        m.aux = t;
        tb.insts.push(m);
      }
    return t;
  }

  void phiCopies(Block* b) {
    for (u32 si = 0; si < b->succs.n; si++) {
      Block* s = b->succs[si];
      bool dup = false;
      for (u32 k = 0; k < si; k++) dup |= b->succs[k] == s;
      if (dup) continue;
      u32 pi = 0;
      while (s->preds[pi] != b) pi++;
      for (Inst* p : s->insts) {
        if (p->op != Op::Phi) break;
        u32 from = cb->insts.n;
        copyTo(tmp(p), p->args[pi]);
        // a phi of values that fit in 32 bits takes them by 32-bit copies
        if (short32() && p->ty == IT_W && p->zeroAbove && p->zeroAbove <= 32)
          for (u32 k = from; k < cb->insts.n; k++)
            if (cb->insts[k].nd && cb->insts[k].r[0] == ptmp[p->id]) copy32(cb->insts[k]);
      }
    }
  }

  // a variable location marker; constants and addresses need no code
  static constexpr u32 PENDING = 1u << 31;
  void dbg(Inst* i) {
    MInst m;
    m.op = OP_DBG;
    m.flags = MF_DBG;
    m.sym = (u32)i->imm;
    m.aux = i->args.n << 8;
    // a condition folded into its branch has no register: unavailable
    for (Inst* a : i->args)
      if (folded[a->id] == 1) { m.aux = 0; put(m); return; }
    for (u32 k = 0; k < i->args.n; k++) {
      Inst* a = i->args[k];
      u32 kind = DK_REG;
      i64 val = 0;
      if (a->op == Op::Const) { kind = isFloatTy(a->ty) ? DK_FCONST : DK_CONST; val = a->imm; }
      else if (a->op == Op::Slot) { kind = DK_SLOTADDR; val = a->imm; }
      else if (a->op == Op::Global) { kind = DK_GLOBAL; val = a->imm; }
      else if (a->op == Op::Func) { kind = DK_FUNC; val = a->imm; }
      else m.r[k] = PENDING | a->id;   // resolved after selection: no vreg numbering of its own
      setDbgKind(m, k, kind);
      if (k == 0) m.imm = val;
      else m.coff = (i32)val;
    }
    put(m);
  }

  void run() {
    mf.name = f.name;
    mf.index = f.index;
    mf.nparams = f.nparams;
    mf.line = f.loc.line;
    mf.file = f.loc.file;
    // jump tables follow the code
    tables.resize(f.blocks.n);
    u32 nb = f.blocks.n;
    for (Block* b : f.blocks)
      if (b->term() && b->term()->op == Op::JumpTable) tables[b->id] = nb++;
    mf.blocks.resize(nb);
    for (Slot& s : f.slots) mf.slots.push(MSlot{s.size, s.align, 0});
    vr.resize(f.nextId);
    ptmp.resize(f.nextId);
    folded.resize(f.nextId);
    for (Block* b : f.blocks) {
      cb = &mf.blocks[b->id];
      if (b->id == 0) { line = mf.line; file = mf.file; site = 0; entry(); }
      Inst* t = b->term();
      if (t && t->op == Op::CondBr && foldable(t->args[0], b)) folded[t->args[0]->id] = 1;
      for (Inst* i : b->insts)
        if (!i->dead && i->op == Op::Select && foldable(i->args[0], b)) folded[i->args[0]->id] = 1;
      for (Inst* i : b->insts) {
        line = i->loc.line;
        file = i->loc.file;
        site = i->loc.site;
        if (i == t) phiCopies(b);
        if (i->op == Op::DbgValue) { dbg(i); continue; }
        if (folded[i->id] == 2) continue;  // computed by its operand's 32-bit form
        // i defines the extension's vreg; if a 32-bit form is missing, the
        // extension still runs on that vreg
        if (Inst* x = fuse32(i)) {
          vr[i->id] = v(x);
          u32 from = cb->insts.n;
          inst(i);
          bool ok = true;
          for (u32 k = from; k < cb->insts.n; k++) {
            MInst& m = cb->insts[k];
            bool last = true;
            for (u32 j = k + 1; j < cb->insts.n; j++)
              if (cb->insts[j].nd && cb->insts[j].r[0] == vr[i->id]) last = false;
            if (m.nd && m.r[0] == vr[i->id] && !w32(m, last)) ok = false;
          }
          if (ok) folded[x->id] = 2;
          continue;
        }
        u32 from = cb->insts.n;
        inst(i);
        // 32-bit forms compute the low half from the operands' low halves
        // and clear the upper one: exact where only the low half is read,
        // or where the value fits in it
        bool fits = i->zeroAbove && i->zeroAbove <= 32;
        if (short32() && i->ty == IT_W && ((i->lowBits && i->lowBits <= 32) || fits)) narrow32(i, from, fits);
        if (i->vol)
          for (u32 k = from; k < cb->insts.n; k++) cb->insts[k].flags |= MF_VOL;
      }
      for (Block* s : b->succs) cb->succs.push(s->id);
    }
    // a value that never got a vreg is unavailable
    for (MBlock& mb : mf.blocks)
      for (MInst& m : mb.insts) {
        if (!(m.flags & MF_DBG)) continue;
        for (u32 k = 0; k < dbgPieces(m); k++)
          if (dbgKind(m, k) == DK_REG && (m.r[k] & PENDING)) {
            m.r[k] = vr[m.r[k] & ~PENDING];
            if (!m.r[k]) setDbgKind(m, k, DK_NONE);
          }
      }
  }
};
