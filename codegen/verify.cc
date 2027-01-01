// rivr - machine IR verification
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/target.h"

void verifyMIR(Target& T, const IRModule& M, const MFunc& f, bool allocated) {
  u32 b = 0, i = 0;
  auto fail = [&](const char* why) {
    fatal("verify-mir: %s %s allocation, function %s, block %u, instruction %u: %s", T.name,
          allocated ? "after" : "before", S(f.name), b, i, why);
  };
  if (!f.blocks.n)
    fail("missing entry block");
  if (f.nvregs < VREG0 || f.vclass.n != f.nvregs - VREG0 || f.vsub.n > f.vclass.n)
    fail("inconsistent virtual register tables");
  for (u8 c : f.vclass)
    if (c >= RC_COUNT)
      fail("invalid register class");
  for (u8 s : f.vsub)
    if (s >= countof(T.ri.sub))
      fail("invalid register restriction");
  for (u32 c = 0; c < RC_COUNT; c++)
    for (u32 r : f.order[c].n ? f.order[c] : T.ri.order[c])
      for (u32 s : T.ri.scratch[c])
        if (T.ri.scratch[c][0] != T.ri.scratch[c][1] && T.ri.overlaps(r, s))
          fail("a scratch register of the spill code in the allocation order");
  for (const MSlot& s : f.slots)
    if (!isPow2(s.align) && !(s.scalable && !s.align))
      fail("invalid slot alignment");

  RegSet physChecked, physValid;
  auto reg = [&](u32 r) {
    if (isVreg(r)) {
      if (allocated)
        fail("virtual register after allocation");
      if (r >= f.nvregs)
        fail("unknown virtual register");
      return;
    }
    if (!physChecked.has(r)) {
      physChecked.set(r);
      char buf[REG_NAME_SIZE], vbuf[REG_NAME_SIZE];
      const char* s = T.regName(r, buf);
      snprintf(vbuf, sizeof vbuf, "v%u", r - VREG0);
      if (s && s[0] && std::string_view(s) != vbuf && T.ri.cls[r] < RC_COUNT)
        physValid.set(r);
    }
    if (!physValid.has(r))
      fail("invalid physical register");
  };
  Vec<u32> uses, defs, edge;
  edge.assign(f.blocks.n, ~0u);
  for (; b < f.blocks.n; b++) {
    const MBlock& B = f.blocks[b];
    i = 0;
    if (B.ehPad >= 0 && (u32)B.ehPad >= f.blocks.n)
      fail("invalid exception landing pad");
    if (B.weight.n && B.weight.n != B.succs.n)
      fail("inconsistent successor weights");
    for (u32 s : B.succs) {
      if (s >= f.blocks.n)
        fail("invalid successor");
      if (edge[s] == b)
        fail("duplicate successor");
      edge[s] = b;
    }
    bool ended = false, left = false;
    u32 behind = ~0u;  // the first instruction after the last branch to the only successor (one before it can be conditional)
    for (; i < B.insts.n; i++) {
      const MInst& m = B.insts[i];
      u32 n = m.nd + m.nu;
      if (n > countof(m.r))
        fail("too many register operands");
      // a safepoint becomes a marker with the allocation
      if ((m.op == OP_DBG || (allocated && m.op == OP_SAFEPOINT)) != bool(m.flags & MF_DBG))
        fail("inconsistent debug marker");
      if (m.op == OP_DBG) {
        if (n || dbgPieces(m) > DBG_PIECES)
          fail("invalid debug operands");
        for (u32 k = 0; k < dbgPieces(m); k++) {
          u32 kind = dbgKind(m, k), val = (u32)(k ? m.coff : m.imm);
          if (kind == DK_REG)
            reg(m.r[k]);
          if ((kind == DK_SPILL && m.r[k] >= f.slots.n) || (kind == DK_SLOTADDR && val >= f.slots.n) ||
              (kind == DK_FUNC && val >= M.funcs.n) || (kind == DK_GLOBAL && val >= M.globals.n) || kind > DK_FUNC)
            fail("invalid debug location");
        }
        continue;
      }
      if (m.op == OP_SAFEPOINT) {
        for (u32 j = 0; j < m.nu; j++)
          reg(m.r[j]);
        for (u32 j = m.nu; j < m.nu + m.aux; j++)
          if (j >= countof(m.r) || m.r[j] >= f.slots.n || !f.slots[m.r[j]].size)
            fail("invalid stack slot of a safepoint");
        continue;
      }
      if (ended)
        fail("instruction after unconditional terminator");
      if (left && behind == ~0u)
        behind = i;
      if (m.op == OP_TABLE) {
        if (n || m.aux != b || m.sym >= f.blocks.n)
          fail("invalid jump table entry");
        continue;
      }
      if (m.indexed() && (m.index < m.nd || m.index + 1u != n ||
                          (!(m.flags & MF_DATA) && (m.base < m.nd || m.base >= m.index))))
        fail("invalid indexed address operands");
      u32 addr = m.flags & (MF_FRAME | MF_INARG | MF_DATA | MF_PCREL);
      if (addr && !isPow2(addr))
        fail("conflicting address flags");
      if ((m.flags & MF_FRAME) && m.sym >= f.slots.n)
        fail("invalid stack slot");
      if (m.op == OP_ASM && (!f.asms || m.sym >= f.asms->n))
        fail("invalid inline assembly reference");
      u8 kind = m.op == OP_ASM ? (u8)SYM_NONE : T.symKind(m.op);
      if ((kind == SYM_DATA || (m.flags & (MF_DATA | MF_PCREL))) && m.sym >= M.globals.n)
        fail("invalid global reference");
      if (kind == SYM_FUNC && m.sym >= M.funcs.n)
        fail("invalid function reference");
      if (kind == SYM_BLOCK) {
        if (m.sym >= f.blocks.n)
          fail("invalid block reference");
        // Label addresses and indirect jumps through a table need no direct edge.
        const Vec<MInst>& dest = f.blocks[m.sym].insts;
        bool isTable = dest.n && dest[0].op == OP_TABLE;
        if ((!m.nd || T.branchDef(m)) && edge[m.sym] != b && !isTable)
          fail("branch destination is not a successor");
        if (!m.nd && !m.nu && !m.pred && B.succs.n == 1 && !isTable)
          left = true, behind = ~0u;
      }
      if (m.op == T.ri.tailCall && !m.pred)
        ended = true;

      if (m.pred)
        reg(m.pred);
      for (u32 k = 0; k < n; k++)
        reg(m.r[k]);
      // Include implicit registers, but only after checking the explicit layout.
      InstOpsView ops = instOperandsView(T, f, m, uses, defs);
      for (u32 k = 0; k < ops.un; k++)
        reg(ops.up[k]);
      for (u32 k = 0; k < ops.dn; k++)
        reg(ops.dp[k]);
    }
    if (behind != ~0u) {
      i = behind;
      fail("instruction after unconditional terminator");
    }
  }
}
