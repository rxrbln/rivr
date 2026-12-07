// rivr - target independent machine code emission driver
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/emit.h"
#include "codegen/frame.h"

// Branches to a block of only a jump go to its target, such blocks nobody
// reaches any more are dropped, then jumps to the following block (past
// empty ones) disappear and conditional branches over one are inverted.
// Every transfer is explicit before this, so only jumps reach a block.
// Debug markers are no instructions here, -g keeps the code.
void Emitter::fallthrough() {
  u32 nb = f.blocks.n;
  // table entries are no instructions of the target
  auto jump = [&](const MInst& m) { return m.op != OP_TABLE && isJump(m); };
  auto cond = [&](const MInst& m) { return m.op != OP_TABLE && isCondBr(m); };
  auto real = [&](u32 b, MInst** last) {
    u32 n = 0;
    for (MInst& m : f.blocks[b].insts)
      if (!(m.flags & MF_DBG)) {
        n++;
        *last = &m;
      }
    return n;
  };
  Vec<i32> to;
  to.resize(nb);
  for (u32 b = 0; b < nb; b++) {
    MInst* last = nullptr;
    to[b] = b && real(b, &last) == 1 && jump(*last) ? (i32)last->sym : -1;
  }
  auto final = [&](u32 b) {
    u32 x = b;
    for (u32 k = 0; k < nb && to[x] >= 0; k++)
      x = (u32)to[x];
    return to[x] >= 0 ? b : x;  // a cycle of jumps stays
  };
  Vec<u32> refs;
  refs.resize(nb);
  for (u32 b = 0; b < nb; b++)
    for (MInst& m : f.blocks[b].insts)
      if (!(m.flags & MF_DBG) && (m.op == OP_TABLE || jump(m) || cond(m))) {
        m.sym = final(m.sym);
        refs[m.sym]++;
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
  // the block that follows b in the code, past empty ones
  auto next = [&](u32 b) {
    u32 x = b + 1;
    MInst* last;
    while (x < nb && !real(x, &last))
      x++;
    return x;
  };
  for (u32 b = 0; b < nb; b++) {
    Vec<MInst>& in = f.blocks[b].insts;
    if (!in.n || (in.back().flags & MF_DBG) || !jump(in.back()))
      continue;
    u32 nx = next(b);
    if (in.back().sym == nx || in.back().sym == b + 1) {
      in.pop();
      continue;
    }
    if (in.n >= 2 && !(in[in.n - 2].flags & MF_DBG) && cond(in[in.n - 2]) && invertible(in[in.n - 2]) &&
        (in[in.n - 2].sym == nx || in[in.n - 2].sym == b + 1)) {
      MInst& br = in[in.n - 2];
      invert(br);
      br.sym = in.back().sym;
      in.pop();
    }
  }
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

void Emitter::run() {
  fallthrough();
  delaySlots();
  prepare();
  u32 nb = f.blocks.n;
  boff.resize(nb + 1);
  pad.resize(nb);
  pad.fill(0);
  Vec<u8> head;
  head.resize(nb);
  head.fill(0);
  // -Os: no padding, functions at the instruction alignment
  u32 la = f.size ? 0 : f.loopAlign ? f.loopAlign
                                    : loopAlign(),
      ll = f.size ? 0 : loopLine(), fw = f.size ? 0 : f.fetch, fb = f.fetchBlock;
  u32 lp = f.loopAlign ? f.loopPad : loopPad();
  // loop heads: the first block with code of a natural loop, where its
  // iterations restart; not a cold block laid out later jumping back. A
  // loop's last block: the latest of its blocks branching back to its head
  Vec<u32> last, back;
  last.resize(nb);
  last.fill(0);
  back.resize(nb);
  if (la || ll || fw) {
    Vec<i32> idom;
    Vec<Vec<u32>> preds, loops;
    blockDominators(f, idom);
    blockPreds(f, preds);
    naturalLoops(idom, preds, loops);
    for (Vec<u32>& body : loops) {
      u32 top = nb;
      for (u32 b : body)
        for (MInst& m : f.blocks[b].insts)
          if (!(m.flags & MF_DBG) && b < top)
            top = b;
      for (u32 b : body)
        for (u32 j = 0; j < f.blocks[b].insts.n; j++) {
          MInst& m = f.blocks[b].insts[j];
          if (!(m.flags & MF_DBG) && m.op != OP_TABLE && (isJump(m) || isCondBr(m)) && m.sym == top &&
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
  Vec<u8> inner;
  inner.resize(nb);
  inner.fill(0);
  if (ll || fw)
    for (u32 h = 1; h < nb; h++) {
      if (!head[h])
        continue;
      inner[h] = 1;
      for (u32 b = h + 1; b <= last[h]; b++)
        if (head[b])
          inner[h] = 0;
    }
  // the fetch placement pads where no instruction runs the nops: before a
  // block the code before does not fall into (a jump, no successors), for
  // an innermost loop entered by falling through at the nearest such block
  // before it (the code between moves along) or before the function (nb),
  // one loop per place; a loop without one pads before its head (970FX
  // User's Manual 6.2: branch targets at fetch block boundaries)
  Vec<u32> host, carry;
  host.resize(nb);
  host.fill(~0u);
  carry.resize(nb + 1);
  carry.fill(0);
  if (fw) {
    u32 gap = nb;
    bool falls = false, seen = false;
    Vec<u8> used;
    used.resize(nb + 1);
    used.fill(0);
    for (u32 b = 0; b < nb; b++) {
      const MInst* lastM = nullptr;
      for (const MInst& m : f.blocks[b].insts)
        if (!(m.flags & MF_DBG))
          lastM = &m;
      if (!lastM)
        continue;
      if (seen && !falls)
        gap = b;
      if (inner[b] && !used[gap]) {
        used[gap] = 1;
        host[b] = gap;
      }
      falls = lastM->op != OP_TABLE && !isJump(*lastM) && f.blocks[b].succs.n;
      seen = true;
    }
  }
  u32 fa = f.size ? codeAlign() : funcAlign() > la ? funcAlign()
                                                   : la;
  u32 base0 = (o.text.n + fa - 1) / fa * fa, base = base0;
  // span: an innermost loop's bytes; with a fetch model those fetched per
  // iteration, from the back edge's destination (from bytes past the head)
  // through its delay slot
  Vec<u32> span, from;
  span.resize(nb);
  span.fill(0);
  from.resize(nb);
  from.fill(0);
  for (u32 b = 0; b < nb; b++) {
    from[b] = list.n;
    for (MInst& m : f.blocks[b].insts)
      list.push(&m);
  }
  for (u32 h = 0; h < nb; h++)
    if (inner[h])
      back[h] += from[last[h]];
  from.fill(0);
  off.resize(list.n);
  size.resize(list.n);
  state.resize(list.n);
  Vec<u8> tmp;
  Vec<Reloc> dummy;
  buf = &tmp;
  rel = &dummy;
  for (u32 round = 0, changed = 1; changed; round++) {
    u32 pos = 0, k = 0;
    base = base0 + carry[nb];
    changed = 0;
    for (u32 b = 0; b < nb; b++) {
      u32 old = pad[b];
      pad[b] = 0;
      if (head[b] && b && la) {
        u32 p = (la - pos % la) % la;
        if (p <= lp)
          pad[b] = p;
      }
      pad[b] += carry[b];
      // the line placement settles in a few rounds, then stays
      if (inner[b] && round >= 8)
        pad[b] = old;
      else if (inner[b] && span[b] && fw) {
        // the least padding to the fewest fetch cycles per iteration, at its host
        u32 best = ~0u, q = 0;
        for (u32 p = 0; p < fb; p += codeAlign())
          if (u32 c = fetchCycles(base + pos + p + from[b], span[b], fw, fb); c < best) {
            best = c;
            q = p;
          }
        if (host[b] == b || host[b] == ~0u)
          pad[b] = q;
        else if (q) {
          carry[host[b]] = (carry[host[b]] + q) % fb;
          changed = 1;
        }
      } else if (inner[b] && span[b] && span[b] <= ll && (base + pos) % ll + span[b] > ll)
        pad[b] = ll - (base + pos) % ll;
      if (inner[b] && pad[b] != old)
        changed = 1;
      if (u32 ba = blockAlign(b))
        pad[b] += (ba - (base + pos + pad[b]) % ba) % ba;
      pos += pad[b];
      boff[b] = pos;
      for (u32 j = 0; j < f.blocks[b].insts.n; j++, k++) {
        tmp.clear();
        dummy.clear();
        if (list[k]->op == OP_TABLE)
          b32(0);
        else if (!(list[k]->flags & MF_DBG))
          encode(*list[k], state[k], pos);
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
      if ((m.flags & MF_DBG) || m.op == OP_TABLE || (!isJump(m) && !isCondBr(m)))
        continue;
      u8 need = relax(m, dest(m) - (i64)off[i]);
      if (need > state[i]) {
        state[i] = need;
        changed = 1;
      }
    }
  }
  while (o.text.n % fa)
    o.text.push(padByte());
  buf = &o.text;
  nops(carry[nb]);
  u32 start = o.text.n;
  rel = &o.relocs;
  ObjFunc& of = o.funcs[f.index];
  u32 lastLine = 0, lastFile = 0;
  // variable ranges follow the markers and end at block boundaries
  Vec<i32> open;
  auto closeVar = [&](u32 v) {
    if (v >= open.n || open[v] < 0)
      return;
    of.vars[(u32)open[v]].end = o.text.n;
    open[v] = -1;
  };
  Vec<u8> blockStart;
  Vec<u32> padAt;
  blockStart.resize(list.n + 1);
  padAt.resize(list.n + 1);
  padAt.fill(0);
  Vec<u32> blockAt;
  blockAt.resize(list.n + 1);
  for (u32 b = 0, s = 0; b < f.blocks.n; s += f.blocks[b++].insts.n) {
    blockStart[s] = 1;
    padAt[s] += pad[b];
    blockAt[s] = b;
  }
  // a shrink-wrapped frame: the CFI state each block's code starts in, the
  // body's within the frame's region, else the entry's
  bool wrapped = f.frameAt.n, body = false, first = false;
  u32 cb = 0;
  auto ends = [&]() {
    u8 a = f.frameAt[cb];
    if (!first && a != FA_NONE)
      body = a != FA_OUT;
  };
  for (u32 k = 0; k < list.n; k++) {
    const MInst& m = *list[k];
    if (padAt[k])
      nops(padAt[k]);
    u32 before = o.text.n;
    if (blockStart[k])
      for (u32 v = 0; v < open.n; v++)
        closeVar(v);
    if (wrapped && blockStart[k]) {
      if (k)
        ends();
      cb = blockAt[k];
      first = true;
    }
    if (wrapped && first && !(m.flags & MF_DBG) && m.op != OP_TABLE) {
      first = false;
      u8 a = f.frameAt[cb];
      bool want = a == FA_NONE ? body : a == FA_IN;
      if (want != body)
        for (CfiEvent e : want ? f.cfiBody : f.cfiEntry) {
          e.off = before;
          of.cfi.push(e);
        }
      body = want;
    }
    if (m.flags & MF_DBG) {
      closeVar(m.sym);
      if (dbgPieces(m)) {
        VarRange r{m.sym, before, before, (u8)dbgPieces(m), {0, 0}, {0, 0}, {0, 0}};
        for (u32 p = 0; p < r.pieces; p++) {
          r.kind[p] = (u8)dbgKind(m, p);
          i64 val = p ? m.coff : m.imm;
          switch (r.kind[p]) {
          case DK_REG: r.reg[p] = m.r[p]; break;
          case DK_SPILL: r.val[p] = f.slots[m.r[p]].offset - f.cfaFromSP; break;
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
    // a row where the source line changes; one address keeps its last row
    if (m.line && (m.line != lastLine || m.file != lastFile)) {
      if (o.lines.n && o.lines.back().off == before)
        o.lines.back() = LineRow{before, m.file, m.line};
      else
        o.lines.push(LineRow{before, m.file, m.line});
      lastLine = m.line;
      lastFile = m.file;
    }
    if (m.cfi & CFI_REMEMBER)
      of.cfi.push(CfiEvent{before, CFI_REMEMBER, 0, 0});
    u32 nrel = o.relocs.n;
    if (m.op == OP_TABLE && m.imm)
      tableAbs(boff[m.sym]);
    else if (m.op == OP_TABLE)
      b32((u32)(boff[m.sym] - boff[m.aux]));
    else
      encode(m, state[k], off[k]);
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
    if (m.cfi & CFI_DEF)
      of.cfi.push(CfiEvent{after, CFI_DEF, 0, m.coff});
    if (m.cfi & CFI_SAVE)
      of.cfi.push(CfiEvent{after, CFI_SAVE, m.creg, m.coff});
    if (m.cfi & CFI_RESTORE)
      of.cfi.push(CfiEvent{after, CFI_RESTORE, m.creg, 0});
    if (m.cfi & CFI_RESTATE)
      of.cfi.push(CfiEvent{after, CFI_RESTATE, 0, 0});
    if (m.cfi & CFI_WINDOW)
      of.cfi.push(CfiEvent{after, CFI_WINDOW, m.creg, m.coff});
    if (m.cfi & CFI_REG)
      of.cfi.push(CfiEvent{after, CFI_REG, m.creg, m.coff});
  }
  for (u32 v = 0; v < open.n; v++)
    closeVar(v);
  for (MSlot& s : f.slots)
    of.slotFb.push(s.offset - f.cfaFromSP);
  of.name = f.name;
  of.off = start;
  of.size = o.text.n - start;
  of.emitted = true;
  of.line = f.line;
  of.file = f.file;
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
      fprintf(out, "\t%s", T.opName(m.op));
      const char* sep = "\t";
      for (u32 j = 0; j < (u32)m.nd + m.nu; j++) {
        fprintf(out, "%s%s", sep, T.regName(m.r[j], b));
        if (m.index && j == m.index && m.shift)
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
      case SYM_FUNC: fprintf(out, "%s%s", sep, S(M.funcs[m.sym]->name)); break;
      case SYM_DATA: fprintf(out, "%s%s", sep, S(M.globals[m.sym].name)); break;
      default: break;
      }
      fputc('\n', out);
    }
  }
  fputc('\n', out);
}

Target* targetByName(const std::string& name) {
  if (name == "rv64")
    return targetRV64();
  if (name == "arm64")
    return targetARM64();
  if (name == "x86-64")
    return targetX86_64();
  if (name == "i386")
    return targetI386();
  if (name == "ppc64")
    return targetPPC64();
  if (name == "ppc64be")
    return targetPPC64BE();
  if (name == "ppc")
    return targetPPC32();
  if (name == "ia64")
    return targetIA64();
  if (name == "arm")
    return targetARM32();
  if (name == "alpha")
    return targetAlpha();
  if (name == "mips" || name == "mipsel")
    return targetMIPS(name == "mips", false);
  if (name == "mips64" || name == "mips64el")
    return targetMIPS(name == "mips64", true);
  if (name == "sparc")
    return targetSPARC();
  if (name == "sparc64")
    return targetSPARC64();
  if (name == "m68k")
    return targetM68K();
  if (name == "hppa")
    return targetHPPA();
  if (name == "sh4")
    return targetSH4();
  if (name == "i860")
    return targetI860();
  if (name == "hppa64")
    return targetHPPA64();
  if (name == "avr")
    return targetAVR();
  return nullptr;
}
