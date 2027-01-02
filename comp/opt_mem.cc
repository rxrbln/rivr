// rivr - SSA optimizations: memory, SROA, promotion, loads, DSE and combining
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include "opt.h"

// --- stack slots to SSA values ---

// The stores to slots that nothing reads go, at any index.
void Opt::unreadSlots() {
  Vec<u32>& owner = scrU32;  // an address' slot + 1
  Vec<u8>&read = scrByte, &gone = scrByte2;
  Vec<Inst*>& addrs = scrInsts;
  owner.assign(f->nextId, 0);
  read.assign(f->slots.n, 0);
  gone.assign(f->slots.n, 0);
  addrs.clear();
  auto reach = [&](Inst* a, u32 s) {
    u32& o = owner[a->id];
    if (o && o != s + 1)
      read[s] = read[o - 1] = 1;
    else if (!o) {
      o = s + 1;
      addrs.push(a);
    }
  };
  for (Block* b : f->blocks)
    for (Inst* i : b->insts)
      if (!i->dead && i->op == Op::Slot)
        reach(i, (u32)i->imm);
  auto writes = [](Inst* u, Inst* a) { return (u->op == Op::Store || u->op == Op::VStore) && !u->vol && u->args[0] == a && u->args[1] != a; };
  for (u32 k = 0; k < addrs.n; k++) {
    Inst* a = addrs[k];
    u32 s = owner[a->id] - 1;
    for (Inst* u : a->users) {
      if (read[s])
        break;
      if (u->op == Op::Add || u->op == Op::Phi || (u->op == Op::Sub && u->args[1] != a))
        reach(u, s);
      else if (!u->dead && u->op != Op::DbgValue && !isCmp(u->op) && !writes(u, a))
        read[s] = 1;
    }
  }
  for (Inst* a : addrs)
    for (u32 k = 0; k < a->args.n && a->op == Op::Phi; k++)
      read[owner[a->id] - 1] |= owner[a->args[k]->id] != owner[a->id];
  bool any = false;
  for (Inst* a : addrs)
    if (u32 s = owner[a->id] - 1; !read[s])
      for (Inst* u : a->users)
        if (writes(u, a)) {
          gone[s] = 1;
          any = true;
        }
  if (!any)
    return;
  // the variables of each slot, whose whole stores leave markers as promote()'s do;
  // other stores end what those say
  Vec<u32> var, next;
  Vec<u8> known;
  auto whole = [&](Inst* i, u32 v) { return i->op == Op::Store && i->args[0]->op == Op::Slot && M->dbgTypes[f->dbgVars[v].type].size == i->size; };
  if (M->debug) {
    var.assign(f->slots.n, 0);
    next.assign(f->dbgVars.n, 0);
    known.assign(f->dbgVars.n, 0);
    for (u32 v = 0; v < f->dbgVars.n; v++)
      if (i32& s = f->dbgVars[v].slot; s >= 0 && gone[(u32)s]) {
        next[v] = var[(u32)s];
        var[(u32)s] = v + 1;
        s = -1;
      }
    for (Inst* a : addrs)
      for (u32 v = a->op == Op::Slot && gone[(u32)a->imm] ? var[(u32)a->imm] : 0; v; v = next[v - 1])
        for (Inst* u : a->users)
          known[v - 1] |= writes(u, a) && whole(u, v - 1);
  }
  for (Block* b : f->blocks)
    for (u32 k = 0; k < b->insts.n; k++) {
      Inst* i = b->insts[k];
      if (i->dead || (i->op != Op::Store && i->op != Op::VStore))
        continue;
      u32 s = owner[i->args[0]->id];
      if (!s || !gone[s - 1])
        continue;
      for (u32 v = M->debug ? var[s - 1] : 0; v; v = next[v - 1])
        if (known[v - 1])
          f->emitAt(b, ++k, Op::DbgValue, IT_VOID, i->loc, whole(i, v - 1) ? i->args[1] : nullptr)->imm = v - 1;
      kill(i);
    }
}

// A slot only loaded and stored at its address, in one size and one kind
// of value (its address does not escape), holds an SSA value: its
// stores define it, its loads use what reaches them, the SSA repair joins
// them with phis, slots start zeroed. A variable kept in it is described
// by markers at the stores instead.
// Scalar replacement of aggregates (Muchnick, 1997, 12.2): a slot only loaded and
// stored at its address plus constants, one size per offset and no two
// accesses overlapping in part, gets a slot of its own per accessed field,
// which promote() makes a value (a struct only inlined code took the
// address of). A store of an integer constant over whole fields (the
// zeroing of a declaration) becomes one per field, of its bytes there.
// Its debug variable becomes unavailable.
static bool trapsTouchSlots(const IRFunc* f) {
  if (!f->hasTraps)
    return false;
  for (const Block* b : f->blocks)
    for (const Inst* i : b->insts)
      if (!i->dead && (i->op == Op::LoadTrap || i->op == Op::StoreTrap) && i->tgt[0]) {
        const Block* tb = i->tgt[0];
        if (tb->succs.n)
          return true;
        for (const Inst* ti : tb->insts)
          if (!ti->dead && (ti->op == Op::Slot || ti->op == Op::Load || ti->op == Op::Store))
            return true;
      }
  return false;
}

void Opt::sroa() {
  if (f->slots.n)
    unreadSlots();
  if (f->hasEh || trapsTouchSlots(f))
    return;
  struct Acc {
    Inst* u;
    i64 off;
  };
  static thread_local Vec<Vec<Acc>> acc;
  auto access = [&](Inst* u, Inst* a) {
    return (u->op == Op::Load || (u->op == Op::Store && u->args[1] != a)) && u->args[0] == a && u->size && !u->vol;
  };
  auto cstore = [&](Inst* u) { return u->op == Op::Store && isC(u->args[1]) && u->args[1]->ty == IT_W; };
  auto copyPair = [&](Inst* u, u32 s, Inst*& ld, Inst*& st) -> bool {
    if (u->dead || u->vol || u->size <= 1)
      return false;
    if (u->op == Op::Load) {
      if (u->ty != IT_W)
        return false;
      ld = u;
      st = nullptr;
      for (Inst* v : ld->users) {
        if (v->dead || v->op == Op::DbgValue)
          continue;
        if (st)
          return false;
        st = v;
      }
      if (!st || st->op != Op::Store || st->vol || st->args[1] != ld || st->args[0] == ld || st->size != ld->size)
        return false;
    } else if (u->op == Op::Store) {
      st = u;
      ld = st->args[1];
      if (!ld || ld->dead || ld->op != Op::Load || ld->vol || ld->ty != IT_W || ld->size != st->size || st->args[0] == ld)
        return false;
      for (Inst* v : ld->users)
        if (!v->dead && v->op != Op::DbgValue && v != st)
          return false;
    } else
      return false;
    if (ld->bb != st->bb)
      return false;
    u32 atLd = indexOf(ld->bb, ld), atSt = indexOf(st->bb, st);
    if (atLd >= atSt)
      return false;
    for (u32 k = atLd + 1; k < atSt; k++) {
      Inst* mid = ld->bb->insts[k];
      if (!mid->dead && mid->op != Op::DbgValue && !isPure(mid))
        return false;
    }
    Inst* other = u == ld ? st : ld;
    i64 ooff = 0;
    Inst* ob = addrBase(other->args[0], ooff);
    if (ob->op == Op::Slot && (u32)ob->imm == s)
      return false;
    return true;
  };
  for (u32 pass = 0; pass < 4; pass++) {
    u32 ns = f->slots.n;
    if (!ns)
      break;
    Vec<u8>& bad = scrByte;
    bad.assign(ns, 0);
    if (acc.n < ns)
      acc.resize(ns);
    for (u32 s = 0; s < ns; s++)
      acc[s].n = 0;
    Vec<u8>& offset = scrByte2;  // an access through slot + constant
    offset.assign(ns, 0);
    auto walk = [&](auto& self, u32 s, Inst* p, i64 off, u32 depth) -> void {
      for (Inst* u : p->users) {
        if (u->dead || u->op == Op::DbgValue)
          continue;
        if (access(u, p)) {
          acc[s].push(Acc{u, off});
          continue;
        }
        if (depth >= 8 || u->op != Op::Add || u->args[0] != p || !isC(u->args[1]) || u->args[1]->imm < 0 ||
            (u64)off + (u64)u->args[1]->imm > (u64)INT64_MAX) {
          bad[s] = 1;
          return;
        }
        offset[s] = 1;
        self(self, s, u, off + u->args[1]->imm, depth + 1);
        if (bad[s])
          return;
      }
    };
    for (Block* b : f->blocks)
      for (Inst* i : b->insts) {
        if (i->dead || i->op != Op::Slot)
          continue;
        u32 s = (u32)i->imm;
        if (!bad[s])
          walk(walk, s, i, 0, 0);
      }
    bool rerun = false;
    for (u32 s = 0; s < ns; s++) {
      if (bad[s] || !acc[s].n)
        continue;
      bool whole = !offset[s];  // every access covers the same bytes
      for (const Acc& x : acc[s])
        whole &= x.u->size == acc[s][0].u->size;
      if (!M->bigEndian && !whole) {
        // Narrow integer loads whose trailing bytes in an unescaped slot are never written (struct padding).
        for (const Acc& x : acc[s]) {
          Inst* u = x.u;
          if (u->op != Op::Load || u->ty != IT_W || u->size <= 1)
            continue;
          i64 lo = x.off, hi = lo + u->size, maxEnd = lo;
          bool hasSt = false, partialLo = false;
          for (const Acc& y : acc[s]) {
            if (y.u->op != Op::Store)
              continue;
            i64 slo = y.off, shi = slo + y.u->size;
            if (shi <= lo || slo >= hi)
              continue;
            hasSt = true;
            if (slo < lo) {
              partialLo = true;
              break;
            }
            if (shi > maxEnd)
              maxEnd = shi;
          }
          if (!hasSt || partialLo || maxEnd >= hi)
            continue;
          i64 span = maxEnd - lo;
          u32 nsz = 1;
          while (nsz < span)
            nsz *= 2;
          if (nsz < u->size) {
            u->size = (u8)nsz;
            u->sign = false;
            rerun = true;
            irEpoch++;
            memEpoch++;
            changed = true;
          }
        }
      }
      if (!offset[s]) {
        u32 sz0 = acc[s][0].u->size;
        bool uniform = true, hasNonCstore = false;
        for (const Acc& x : acc[s]) {
          if (x.u->size != sz0) {
            uniform = false;
            break;
          }
          hasNonCstore |= !cstore(x.u);
        }
        if (uniform && hasNonCstore)
          continue;
      }
      // constant stores and chunked copy pairs spanning fields split at them
      struct Wide {
        Acc x;
        Inst *ld, *st;
        bool isCs;
      };
      Vec<Acc> a;
      Vec<Wide> wide;
      for (Acc& x : acc[s]) {
        if (cstore(x.u))
          wide.push(Wide{x, nullptr, nullptr, true});
        else {
          Inst *ld, *st;
          if (copyPair(x.u, s, ld, st))
            wide.push(Wide{x, ld, st, false});
          else
            a.push(x);
        }
      }
      for (Wide& w : wide) {
        bool field = false, overlaps = false;
        i64 wl = w.x.off, wh = wl + w.x.u->size;
        for (Acc& x : a) {
          if (x.off == w.x.off && x.u->size == w.x.u->size)
            field = true;
          if (x.off < wh && x.off + x.u->size > wl)
            overlaps = true;
        }
        if (field || (!w.isCs && !overlaps))
          a.push(w.x);
      }
      auto byOff = [](const Acc& x, const Acc& y) { return x.off < y.off; };
      msort(a, byOff);
      // fields: one size per offset, inside the slot, apart from each other
      u32 groups = 0;
      bool ok = true;
      for (u32 k = 0; k < a.n && ok; k++) {
        if (a[k].off + a[k].u->size > (i64)f->slots[s].size)
          ok = false;
        if (!k || a[k].off != a[k - 1].off)
          groups++;
        else if (a[k].u->size != a[k - 1].u->size)
          ok = false;
        if (k && a[k].off != a[k - 1].off && a[k - 1].off + a[k - 1].u->size > a[k].off)
          ok = false;
      }
      // a wide store or copy covers fields whole (and aligned for copies)
      Vec<Wide> split;
      for (Wide& w : wide) {
        bool field = false;
        for (Acc& x : a)
          field |= x.u == w.x.u;
        if (field)
          continue;
        u32 covered = 0;
        for (u32 k = 0; k < a.n && ok; k++) {
          if (k && a[k].off == a[k - 1].off)
            continue;
          i64 lo = a[k].off, hi = lo + a[k].u->size, wl = w.x.off, wh = wl + w.x.u->size;
          if (hi <= wl || lo >= wh)
            continue;
          if (lo < wl || hi > wh)
            ok = false;
          if (!w.isCs && (u64)(lo - wl) % a[k].u->size != 0)
            ok = false;
          covered += a[k].u->size;
        }
        if (!w.isCs && (w.x.u->op == Op::Load ? covered != w.x.u->size : covered == 0))
          ok = false;
        split.push(w);
      }
      if (!ok || (groups == 1 && !offset[s] && !split.n))
        continue;
      auto fieldFloatTy = [&](u32 k, u32 fs) -> u8 {
        i64 lo = a[k].off;
        u8 ft = (a[k].u->op == Op::Store ? a[k].u->args[1] : a[k].u)->ty;
        if (!isFloatTy(ft) || floatBits(ft) != fs * 8)
          return IT_W;
        for (u32 j = k + 1; j < a.n && a[j].off == lo; j++)
          if ((a[j].u->op == Op::Store ? a[j].u->args[1] : a[j].u)->ty != ft)
            return IT_W;
        return ft;
      };
      // each field a wide store or copy covers gets its split access
      Vec<Acc> made;
      for (Wide& w : split) {
        if (w.isCs) {
          u64 v = (u64)w.x.u->args[1]->imm;
          u32 n = w.x.u->size;
          for (u32 k = 0; k < a.n; k++) {
            if (k && a[k].off == a[k - 1].off)
              continue;
            i64 lo = a[k].off;
            u32 fs = a[k].u->size;
            if (lo < w.x.off || lo + fs > w.x.off + n)
              continue;
            u64 fv = 0;
            for (u32 j = 0; j < fs; j++) {
              u32 m = (u32)(lo - w.x.off) + (M->bigEndian ? j : fs - 1 - j);
              u32 sh = 8 * (M->bigEndian ? n - 1 - m : m);
              fv = fv << 8 | (sh < 64 ? v >> sh & 0xff : 0);
            }
            // before the wide store; its address becomes the field's slot below
            u32 at = indexOf(w.x.u->bb, w.x.u);
            u8 ty = fieldFloatTy(k, fs);
            Inst* st = insertAt(w.x.u->bb, at, Op::Store, IT_VOID, w.x.u->loc);
            st->size = (u8)fs;
            addArg(st, w.x.u->args[0]);
            addArg(st, constBefore(st, ty != IT_W ? (i64)fv : canonW((i64)fv, M->wordBits), ty));
            made.push(Acc{st, lo});
          }
          kill(w.x.u);
          continue;
        }
        Inst *ld = w.ld, *st = w.st;
        if (ld->dead || st->dead)
          continue;
        bool isSrc = w.x.u == ld;
        Inst* other = isSrc ? st : ld;
        Inst* otherBase = other->args[0];
        u32 n = w.x.u->size;
        struct SplitCopy {
          Inst* nld;
          Inst* dst;
          u32 fs;
          u8 tc;
          i64 lo;
        };
        SmallVec<SplitCopy, 8> pend;
        for (u32 k = 0; k < a.n; k++) {
          if (k && a[k].off == a[k - 1].off)
            continue;
          i64 lo = a[k].off;
          u32 fs = a[k].u->size;
          if (lo < w.x.off || lo + fs > w.x.off + n)
            continue;
          u8 ty = fieldFloatTy(k, fs);
          u8 ftc = a[k].u->tc;
          for (u32 j = k + 1; j < a.n && a[j].off == lo; j++)
            if (a[j].u->tc != ftc) {
              ftc = TC_ANY;
              break;
            }
          i64 rel = lo - w.x.off;
          Inst* oaddr = otherBase;
          if (rel) {
            Inst* krel = constBefore(st, rel, IT_W);
            oaddr = insertAt(st->bb, indexOf(st->bb, st), Op::Add, IT_W, st->loc, otherBase);
            addArg(oaddr, krel);
          }
          Inst* nld = insertAt(st->bb, indexOf(st->bb, st), Op::Load, ty, ld->loc);
          nld->size = (u8)fs;
          nld->tc = isSrc ? ftc : (u8)TC_ANY;
          addArg(nld, isSrc ? w.x.u->args[0] : oaddr);
          pend.push(SplitCopy{nld, isSrc ? oaddr : w.x.u->args[0], fs, isSrc ? (u8)TC_ANY : ftc, lo});
        }
        for (const SplitCopy& p : pend) {
          Inst* nst = insertAt(st->bb, indexOf(st->bb, st), Op::Store, IT_VOID, st->loc);
          nst->size = (u8)p.fs;
          nst->tc = p.tc;
          addArg(nst, p.dst);
          addArg(nst, p.nld);
          made.push(Acc{isSrc ? p.nld : nst, p.lo});
        }
        kill(st);
        kill(ld);
        i64 ooff = 0;
        Inst* ob = addrBase(otherBase, ooff);
        if (ob->op == Op::Slot && (u32)ob->imm < ns) {
          bad[(u32)ob->imm] = 1;
          rerun = true;
        }
      }
      for (Acc& x : made)
        a.push(x);
      msort(a, byOff);
      Block* entry = f->blocks[0];
      Inst* ns2 = nullptr;
      for (u32 k = 0; k < a.n; k++) {
        if (!k || a[k].off != a[k - 1].off) {
          u32 sz = a[k].u->size;
          f->slots.push(Slot{sz, sz});
          ns2 = insertAt(entry, 0, Op::Slot, IT_W, f->loc);
          ns2->imm = f->slots.n - 1;
        }
        setArg(a[k].u, 0, ns2);
      }
      // markers of the old slot's address describe nothing now
      if (M->debug) {
        for (Block* b : f->blocks)
          for (Inst* i : b->insts)
            if (!i->dead && i->op == Op::DbgValue)
              for (Inst* x : i->args)
                if (x->op == Op::Slot && x->imm == (i64)s) {
                  kill(i);
                  break;
                }
        for (DbgVar& v : f->dbgVars)
          if (v.slot == (i32)s)
            v.slot = -1;
      }
      f->slots[s].size = 0;
      f->slots[s].align = 1;
      changed = true;
    }
    if (!rerun)
      break;
  }
  trimNestedVec(acc, 64, 1024);
}

void Opt::promote() {
  u32 ns = f->slots.n;
  if (f->hasEh || trapsTouchSlots(f) || !ns)
    return;
  Vec<u8>& bad = scrByte;
  Vec<u8>& kind = scrByte2;
  Vec<u8>& sizes = scrDem;
  bad.assign(ns, 0);
  kind.assign(ns, 0);
  sizes.assign(ns, 0);
  static thread_local Vec<Vec<Inst*>> acc, slotDefs;
  if (acc.n < ns) {
    acc.resize(ns);
    slotDefs.resize(ns);
  }
  for (u32 s = 0; s < ns; s++) {
    acc[s].n = 0;
    slotDefs[s].n = 0;
  }
  for (Block* b : f->blocks)
    for (Inst* i : b->insts) {
      if (i->dead)
        continue;
      if (i->op == Op::SlotEnd) {
        u32 s = (u32)i->imm;
        if (s < ns)
          acc[s].push(i);
        continue;
      }
      if (i->op != Op::Slot)
        continue;
      u32 s = (u32)i->imm;
      slotDefs[s].push(i);
      for (Inst* u : i->users) {
        if (u->op == Op::DbgValue)
          continue;
        Inst* v = u->op == Op::Store ? u->args[1] : u;
        u32 size = u->size;
        bool ok = (u->op == Op::Load || (u->op == Op::Store && v != i)) && u->args[0] == i && size && !u->vol &&
                  size <= f->slots[s].size &&
                  (isFloatTy(v->ty)  ? floatBits(v->ty) == size * 8
                   : isWideTy(v->ty) ? intBits(v->ty, M->wordBits) == size * 8
                                     : v->ty == IT_W && size * 8 <= M->wordBits);
        bool wordBitcast = ok && kind[s] && sizes[s] == size && size * 8 == M->wordBits &&
                           ((kind[s] == IT_W + 1 && isFloatTy(v->ty) && floatBits(v->ty) == M->wordBits) ||
                            (v->ty == IT_W && isFloatTy((u8)(kind[s] - 1)) && floatBits((u8)(kind[s] - 1)) == M->wordBits));
        if (ok && kind[s] && (sizes[s] != size || (kind[s] != v->ty + 1 && !wordBitcast)))
          ok = false;
        if (!ok) {
          bad[s] = 1;
          continue;
        }
        if (!kind[s] || wordBitcast)
          kind[s] = (u8)((wordBitcast ? (u8)IT_W : v->ty) + 1);
        sizes[s] = (u8)size;
        acc[s].push(u);
      }
    }
  bool any = false;
  for (u32 s = 0; s < ns; s++)
    if (!bad[s] && kind[s] && acc[s].n) {
      any = true;
      break;
    }
  if (!any) {
    trimNestedVec(acc, 64, 1024);
    trimNestedVec(slotDefs, 64, 1024);
    return;
  }
  for (u32 k = 0; k < f->blocks.n; k++)
    f->blocks[k]->id = k;
  // the place of each access in its block, and the blocks of a slot by the order of their first access
  static thread_local Vec<u32> place, rank, seenBy, dirtyValMark;
  static thread_local u32 dirtyValGen = 0;
  static thread_local Vec<Pair<u64, Inst*>> order;
  static thread_local Vec<Inst*> zeros, dirtyVals;
  if (place.n < f->nextId)
    place.resize(f->nextId);
  if (rank.n < f->blocks.n)
    rank.resize(f->blocks.n);
  seenBy.assign(f->blocks.n, 0);
  for (Block* b : f->blocks)
    for (u32 k = 0; k < b->insts.n; k++)
      if (Inst* i = b->insts[k]; i->op == Op::Load || i->op == Op::Store || i->op == Op::SlotEnd)
        place[i->id] = k;
  zeros.clear();
  dirtyVals.clear();
  if (++dirtyValGen == 0) {
    dirtyValMark.fill(0);
    dirtyValGen = 1;
  }
  auto killPromotedStore = [&](Inst* st) {
    irEpoch++;
    memEpoch++;
    for (Inst* u : st->users)
      if (u->op == Op::DbgValue && !u->dead) {
        for (Inst* a : u->args)
          if (a != st)
            removeUser(a, u);
        u->args.clear();
      }
    Inst* sv = st->args[1];
    st->args.clear();
    st->dead = true;
    if (!sv->dead) {
      if (sv->users.n >= 32) {
        if (sv->id >= dirtyValMark.n) {
          u32 old = dirtyValMark.n;
          dirtyValMark.resize(f->nextId > sv->id + 1 ? f->nextId : sv->id + 1);
          memset(dirtyValMark.p + old, 0, (dirtyValMark.n - old) * sizeof(u32));
        }
        if (dirtyValMark[sv->id] != dirtyValGen) {
          dirtyValMark[sv->id] = dirtyValGen;
          dirtyVals.push(sv);
        }
      } else
        removeUser(sv, st);
    }
  };
  auto flushDirtyVals = [&]() {
    for (Inst* v : dirtyVals) {
      removeDeadUsers(v);
      if (irRealUsers(v, 5) <= 4)
        for (Inst* u : v->users)
          u->touched = true;
    }
    dirtyVals.clear();
    if (++dirtyValGen == 0) {
      dirtyValMark.fill(0);
      dirtyValGen = 1;
    }
  };
  struct MultiSlot {
    u32 slot;
    u8 ty;
    u32 accOff, accN;
    u32 defOff, defN;
    u32 useOff, useN;
    Inst* zero;
  };
  static thread_local Vec<MultiSlot> multi;
  static thread_local Vec<Inst*> multiAcc;
  static thread_local Vec<u32> multiDefs, multiUses;
  multi.clear();
  multiAcc.clear();
  multiDefs.clear();
  multiUses.clear();
  Block* entry = f->blocks[0];
  for (u32 s = 0; s < ns; s++) {
    if (bad[s] || !kind[s] || !acc[s].n)
      continue;
    // All non-DbgValue users of slot s's Op::Slot defs are in acc[s] and about
    // to be detached; stripping them once avoids O(n^2) removeUser scans.
    for (Inst* si : slotDefs[s]) {
      u32 w = 0;
      for (Inst* u : si->users)
        if (u->op == Op::DbgValue)
          si->users[w++] = u;
      si->users.n = w;
    }
    u8 ty = (u8)(kind[s] - 1);
    Inst* zero = nullptr;
    auto getZero = [&]() -> Inst* {
      if (!zero) {
        zero = f->newConst(0, ty, entry, f->loc);
        zeros.push(zero);
      }
      return zero;
    };
    // in block order: the last store of each block defines its end
    order.clear();
    u32 nb = 0;
    for (Inst* a : acc[s]) {
      const u32 id = a->bb->id;
      if (seenBy[id] != s + 1) {
        seenBy[id] = s + 1;
        rank[id] = nb++;
      }
      order.push(makePair((u64)rank[id] << 32 | place[a->id], a));
    }
    std::sort(order.p, order.p + order.n, [](const Pair<u64, Inst*>& x, const Pair<u64, Inst*>& y) { return x.first < y.first; });
    // Fast paths for single-block / store-before-load / entry-only defined slots (avoid CFG walk & phis).
    u32 nDefBlks = 0;
    Block *onlyDefBlk = nullptr, *scanBlk = nullptr;
    Inst* entryEndVal = nullptr;
    bool sawDefInBlk = false, anyLoadBeforeDef = false;
    u32 defOff = multiDefs.n, useOff = multiUses.n;
    u32 lastUseBlk = ~0u;
    for (const Pair<u64, Inst*>& p : order) {
      Inst* i = p.second;
      if (i->bb != scanBlk) {
        scanBlk = i->bb;
        sawDefInBlk = false;
      }
      if (i->op == Op::Store || i->op == Op::SlotEnd) {
        if (!sawDefInBlk)
          multiDefs.push(i->bb->id);
        sawDefInBlk = true;
        if (i->bb != onlyDefBlk) {
          nDefBlks++;
          onlyDefBlk = i->bb;
        }
        if (i->op == Op::Store) {
          Inst* sv = i->args[1];
          if (sv->ty != ty) {
            u32 k = place[i->id];
            while (i->bb->insts[k] != i)
              k++;
            sv = insertAt(i->bb, k, Op::Bitcast, ty, i->loc, sv);
            setArg(i, 1, sv);
          }
          if (i->bb == entry)
            entryEndVal = sv;
        } else if (i->bb == entry) {
          entryEndVal = getZero();
        }
      } else if (!sawDefInBlk) {
        anyLoadBeforeDef = true;
        if (lastUseBlk != i->bb->id) {
          lastUseBlk = i->bb->id;
          multiUses.push(i->bb->id);
        }
      }
    }
    const bool domEntryDef = (nDefBlks == 0 || (nDefBlks == 1 && onlyDefBlk == entry));
    if (anyLoadBeforeDef && !domEntryDef) {
      u32 accOff = multiAcc.n;
      for (const Pair<u64, Inst*>& p : order)
        multiAcc.push(p.second);
      multi.push(MultiSlot{s, ty, accOff, order.n, defOff, multiDefs.n - defOff, useOff, multiUses.n - useOff, zero});
      continue;
    }
    multiDefs.n = defOff;
    multiUses.n = useOff;
    Vec<i32> vars;
    if (M->debug)
      for (u32 v = 0; v < f->dbgVars.n; v++)
        if (f->dbgVars[v].slot == (i32)s) {
          vars.push((i32)v);
          f->dbgVars[v].slot = -1;
        }
    Block* b = nullptr;
    Inst* cur = nullptr;
    for (const Pair<u64, Inst*>& p : order) {
      Inst* i = p.second;
      if (i->bb != b) {
        b = i->bb;
        cur = nullptr;
      }
      if (i->dead)
        continue;
      if (i->op == Op::SlotEnd) {
        cur = getZero();
        kill(i);
        continue;
      }
      if (i->op == Op::Store) {
        cur = i->args[1];
        if (vars.n) {
          // behind the store, which phis and other values have moved up
          u32 k = place[i->id];
          while (b->insts[k] != i)
            k++;
          for (i32 v : vars) {
            Inst* d = f->emitAt(b, ++k, Op::DbgValue, IT_VOID, i->loc, cur);
            d->imm = v;
          }
        }
        killPromotedStore(i);
        continue;
      }
      Inst* v = cur ? cur : ((b == entry || !entryEndVal) ? getZero() : entryEndVal);
      if (i->ty != ty) {
        i->size = 0;
        i->sign = 0;
        i->vol = 0;
        i->tc = 0;
        i->imm = 0;
        mutate1(i, Op::Bitcast, v);
        memEpoch++;
      } else if (i->size * 8u >= M->wordBits || isFloatTy(ty)) {
        if (domEntryDef && entryEndVal == i)
          entryEndVal = v;
        replace(i, v);
      } else
        toExt(i, v);
    }
    f->slots[s].size = 0;
    f->slots[s].align = 1;
    changed = true;
  }
  flushDirtyVals();

  // Multi-def slots: Cytron et al. (1991) / Cooper-Harvey-Kennedy (2001) pruned
  // IDF phi placement + single-pass dominator-tree renaming over all slots.
  if (multi.n) {
    ensureDomKids();
    u32 nb = f->blocks.n, nm = multi.n;
    auto getMZero = [&](u32 mi) -> Inst* {
      if (!multi[mi].zero) {
        multi[mi].zero = f->newConst(0, multi[mi].ty, entry, f->loc);
        zeros.push(multi[mi].zero);
      }
      return multi[mi].zero;
    };
    // Dominance frontiers for all reachable blocks (Cooper-Harvey-Kennedy 2001).
    static thread_local Vec<Vec<u32>> df;
    static thread_local Vec<u32> dfMark, defMark, liveMark, phiMark, wlMark, wl;
    if (df.n < nb)
      df.resize(nb);
    for (u32 b = 0; b < nb; b++)
      df[b].n = 0;
    dfMark.assign(nb, 0);
    for (Block* b : rpo) {
      if (b->preds.n < 2)
        continue;
      u32 bid = b->id;
      i32 ib = idom[bid];
      for (Block* p : b->preds) {
        if (this->order[p->id] < 0)
          continue;
        i32 run = (i32)p->id;
        while (run >= 0 && run != ib) {
          if (dfMark[(u32)run] != bid + 1) {
            dfMark[(u32)run] = bid + 1;
            df[(u32)run].push(bid);
          }
          if (idom[(u32)run] == run)
            break;
          run = idom[(u32)run];
        }
      }
    }
    defMark.assign(nb, 0);
    liveMark.assign(nb, 0);
    phiMark.assign(nb, 0);
    wlMark.assign(nb, 0);
    struct SlotPhi {
      u32 mi;
      Inst* phi;
    };
    static thread_local Vec<Vec<SlotPhi>> blkPhis;
    static thread_local Vec<Inst*> createdPhis;
    if (blkPhis.n < nb)
      blkPhis.resize(nb);
    for (u32 b = 0; b < nb; b++)
      blkPhis[b].n = 0;
    createdPhis.clear();
    for (u32 mi = 0; mi < nm; mi++) {
      u32 gen = mi + 1;
      const MultiSlot& ms = multi[mi];
      for (u32 k = 0; k < ms.defN; k++) {
        u32 bid = multiDefs[ms.defOff + k];
        if (this->order[bid] >= 0)
          defMark[bid] = gen;
      }
      // Sparse backward live-in from blocks that load before any local def.
      wl.clear();
      for (u32 k = 0; k < ms.useN; k++) {
        u32 bid = multiUses[ms.useOff + k];
        if (this->order[bid] >= 0 && liveMark[bid] != gen) {
          liveMark[bid] = gen;
          wl.push(bid);
        }
      }
      while (wl.n) {
        u32 bid = wl.back();
        wl.pop();
        for (Block* p : f->blocks[bid]->preds) {
          u32 pid = p->id;
          if (this->order[pid] >= 0 && defMark[pid] != gen && liveMark[pid] != gen) {
            liveMark[pid] = gen;
            wl.push(pid);
          }
        }
      }
      // Iterated dominance frontier, pruned to live-in blocks.
      wl.clear();
      for (u32 k = 0; k < ms.defN; k++) {
        u32 bid = multiDefs[ms.defOff + k];
        if (this->order[bid] >= 0 && wlMark[bid] != gen) {
          wlMark[bid] = gen;
          wl.push(bid);
        }
      }
      while (wl.n) {
        u32 w = wl.back();
        wl.pop();
        for (u32 y : df[w]) {
          if (phiMark[y] != gen && liveMark[y] == gen) {
            phiMark[y] = gen;
            Block* yb = f->blocks[y];
            Inst* phi = f->newInst(Op::Phi, ms.ty, yb, yb->insts.n ? yb->insts[0]->loc : Loc());
            phi->args.assign(yb->preds.n, nullptr);
            blkPhis[y].push(SlotPhi{mi, phi});
            createdPhis.push(phi);
            if (wlMark[y] != gen) {
              wlMark[y] = gen;
              wl.push(y);
            }
          }
        }
      }
    }
    // Batch-insert created phis at the front of each block in one memmove.
    for (u32 b = 0; b < nb; b++) {
      u32 pn = blkPhis[b].n;
      if (!pn)
        continue;
      Block* bb = f->blocks[b];
      u32 oldN = bb->insts.n;
      bb->insts.resize(oldN + pn);
      if (oldN)
        memmove(bb->insts.p + pn, bb->insts.p, oldN * sizeof(Inst*));
      for (u32 k = 0; k < pn; k++)
        bb->insts.p[k] = blkPhis[b][k].phi;
    }
    // Collect per-block accesses for reachable blocks; dispose unreachable accesses directly.
    static thread_local Vec<u32> blkAccOff, blkAccCur;
    static thread_local Vec<Pair<u32, Inst*>> blkAcc;
    blkAccOff.assign(nb + 1, 0);
    for (u32 mi = 0; mi < nm; mi++) {
      const MultiSlot& ms = multi[mi];
      for (u32 k = 0; k < ms.accN; k++) {
        Inst* i = multiAcc[ms.accOff + k];
        if (this->order[i->bb->id] >= 0) {
          blkAccOff[i->bb->id + 1]++;
        } else if (!i->dead) {
          if (i->op == Op::SlotEnd)
            kill(i);
          else if (i->op == Op::Store)
            killPromotedStore(i);
          else {
            Inst* v = getMZero(mi);
            if (i->ty != ms.ty) {
              i->size = 0;
              i->sign = 0;
              i->vol = 0;
              i->tc = 0;
              i->imm = 0;
              mutate1(i, Op::Bitcast, v);
              memEpoch++;
            } else if (i->size * 8u >= M->wordBits || isFloatTy(ms.ty))
              replace(i, v);
            else
              toExt(i, v);
          }
        }
      }
    }
    for (u32 b = 0; b < nb; b++)
      blkAccOff[b + 1] += blkAccOff[b];
    blkAcc.resize(blkAccOff[nb]);
    blkAccCur.resize(nb);
    memcpy(blkAccCur.p, blkAccOff.p, nb * sizeof(u32));
    for (u32 mi = 0; mi < nm; mi++) {
      const MultiSlot& ms = multi[mi];
      for (u32 k = 0; k < ms.accN; k++) {
        Inst* i = multiAcc[ms.accOff + k];
        u32 bid = i->bb->id;
        if (this->order[bid] >= 0)
          blkAcc[blkAccCur[bid]++] = makePair(mi, i);
      }
    }
    for (u32 b = 0; b < nb; b++) {
      u32 lo = blkAccOff[b], hi = blkAccOff[b + 1];
      if (hi - lo > 1)
        std::sort(blkAcc.p + lo, blkAcc.p + hi,
                  [&](const Pair<u32, Inst*>& x, const Pair<u32, Inst*>& y) { return place[x.second->id] < place[y.second->id]; });
    }
    // Debug variable mapping for multi-def slots (only when -g is active).
    Vec<Vec<i32>> mDbgVars;
    if (M->debug && f->dbgVars.n) {
      mDbgVars.resize(nm);
      Vec<i32> slotToMi;
      slotToMi.assign(ns, -1);
      for (u32 mi = 0; mi < nm; mi++)
        slotToMi[multi[mi].slot] = (i32)mi;
      for (u32 v = 0; v < f->dbgVars.n; v++) {
        i32 sl = f->dbgVars[v].slot;
        if (sl >= 0 && (u32)sl < ns && slotToMi[(u32)sl] >= 0) {
          mDbgVars[(u32)slotToMi[(u32)sl]].push((i32)v);
          f->dbgVars[v].slot = -1;
        }
      }
    }
    // Single dominator-tree DFS renaming pass across all multi-def slots.
    static thread_local Vec<Inst*> curVal;
    static thread_local Vec<Pair<u32, Inst*>> undo;
    static thread_local Vec<u32> marks;
    curVal.assign(nm, nullptr);
    undo.clear();
    marks.clear();
    domWalk(
        [&](Block* b) {
          marks.push(undo.n);
          u32 bid = b->id;
          for (const SlotPhi& sp : blkPhis[bid]) {
            undo.push(makePair(sp.mi, curVal[sp.mi]));
            curVal[sp.mi] = sp.phi;
          }
          for (u32 ak = blkAccOff[bid], ae = blkAccOff[bid + 1]; ak < ae; ak++) {
            u32 mi = blkAcc[ak].first;
            Inst* i = blkAcc[ak].second;
            if (i->dead)
              continue;
            if (i->op == Op::SlotEnd) {
              undo.push(makePair(mi, curVal[mi]));
              curVal[mi] = getMZero(mi);
              kill(i);
              continue;
            }
            if (i->op == Op::Store) {
              Inst* sv = i->args[1];
              undo.push(makePair(mi, curVal[mi]));
              curVal[mi] = sv;
              if (mDbgVars.n && mDbgVars[mi].n) {
                u32 k = place[i->id];
                while (b->insts[k] != i)
                  k++;
                for (i32 v : mDbgVars[mi]) {
                  Inst* d = f->emitAt(b, ++k, Op::DbgValue, IT_VOID, i->loc, sv);
                  d->imm = v;
                }
              }
              killPromotedStore(i);
              continue;
            }
            Inst* v = curVal[mi] ? curVal[mi] : getMZero(mi);
            u8 ty = multi[mi].ty;
            if (i->ty != ty) {
              i->size = 0;
              i->sign = 0;
              i->vol = 0;
              i->tc = 0;
              i->imm = 0;
              mutate1(i, Op::Bitcast, v);
              memEpoch++;
            } else if (i->size * 8u >= M->wordBits || isFloatTy(ty))
              replace(i, v);
            else
              toExt(i, v);
          }
          for (Block* s : b->succs) {
            u32 sid = s->id;
            if (!blkPhis[sid].n)
              continue;
            for (u32 pk = 0; pk < s->preds.n; pk++) {
              if (s->preds[pk] != b)
                continue;
              for (const SlotPhi& sp : blkPhis[sid]) {
                if (!sp.phi->args[pk]) {
                  Inst* v = curVal[sp.mi] ? curVal[sp.mi] : getMZero(sp.mi);
                  sp.phi->args[pk] = v;
                  v->users.push(sp.phi);
                }
              }
            }
          }
        },
        [&]() {
          u32 mark = marks.back();
          marks.pop();
          while (undo.n > mark) {
            curVal[undo.back().first] = undo.back().second;
            undo.pop();
          }
        });
    // Fill any unreachable-predecessor phi inputs with zero.
    for (u32 b = 0; b < nb; b++)
      for (const SlotPhi& sp : blkPhis[b])
        for (u32 pk = 0; pk < sp.phi->args.n; pk++)
          if (!sp.phi->args[pk]) {
            Inst* v = getMZero(sp.mi);
            sp.phi->args[pk] = v;
            v->users.push(sp.phi);
          }
    // Collapse any trivial phis created by IDF (same value on all non-self arms).
    bool phiProg = createdPhis.n != 0;
    while (phiProg) {
      phiProg = false;
      u32 w = 0;
      for (u32 k = 0; k < createdPhis.n; k++) {
        Inst* ph = createdPhis[k];
        if (ph->dead)
          continue;
        Inst* same = nullptr;
        bool trivial = true;
        for (Inst* a : ph->args) {
          if (a == ph || a == same)
            continue;
          if (same) {
            trivial = false;
            break;
          }
          same = a;
        }
        if (trivial && same) {
          replace(ph, same);
          phiProg = true;
        } else
          createdPhis[w++] = ph;
      }
      createdPhis.n = w;
    }
    for (u32 mi = 0; mi < nm; mi++) {
      u32 s = multi[mi].slot;
      f->slots[s].size = 0;
      f->slots[s].align = 1;
    }
    changed = true;
    flushDirtyVals();
    trimNestedVec(df, 64, 1024);
    trimNestedVec(blkPhis, 64, 1024);
    trimVec(dfMark, 65536);
    trimVec(defMark, 65536);
    trimVec(liveMark, 65536);
    trimVec(phiMark, 65536);
    trimVec(wlMark, 65536);
    trimVec(wl, 65536);
    trimVec(createdPhis, 65536);
    trimVec(blkAccOff, 65536);
    trimVec(blkAccCur, 65536);
    trimVec(blkAcc, 65536);
    trimVec(curVal, 65536);
    trimVec(undo, 65536);
    trimVec(marks, 65536);
  }
  if (zeros.n) {
    u32 ins = 0;
    while (ins < entry->insts.n && (entry->insts[ins]->op == Op::Phi || entry->insts[ins]->op == Op::Arg))
      ins++;
    u32 oldN = entry->insts.n;
    entry->insts.resize(oldN + zeros.n);
    if (oldN > ins)
      memmove(entry->insts.p + ins + zeros.n, entry->insts.p + ins, (oldN - ins) * sizeof(Inst*));
    memcpy(entry->insts.p + ins, zeros.p, zeros.n * sizeof(Inst*));
  }
  trimNestedVec(acc, 64, 1024);
  trimNestedVec(slotDefs, 64, 1024);
  trimVec(place, 65536);
  trimVec(rank, 65536);
  trimVec(seenBy, 65536);
  trimVec(dirtyValMark, 65536);
  trimVec(dirtyVals, 65536);
  trimVec(order, 65536);
  trimVec(zeros, 65536);
  trimVec(multi, 65536);
  trimVec(multiAcc, 65536);
  trimVec(multiDefs, 65536);
  trimVec(multiUses, 65536);
}

// a load of full lanes that only stores of the same lanes use: of any lane type
bool Opt::onlyCopied(Inst* l) {
  if (l->op != Op::VLoad || !wholeVec(l) || l->size != laneBytes(l->ty))
    return false;
  for (Inst* u : l->users)
    if (u->op != Op::DbgValue && (u->op != Op::VStore || u->args[1] != l || wholeVec(u) != wholeVec(l) || u->size != l->size))
      return false;
  return true;
}

// The vector length for n lanes of size bytes at position at of block b: on
// partial units that of the VLen before it, or a new one where no operation up
// to the next needs another; null where there is none.
Inst* Opt::vlAt(Block* b, u32& at, u32 n, u32 size) {
  if (M->vec.bytes) {
    Inst* c = insertAt(b, at++, Op::Const, IT_W, f->loc);
    c->imm = n;
    return c;
  }
  auto ends = [](Inst* i) { return i->op == Op::VLen || isCall(i->op) || i->op == Op::Syscall || i->op == Op::Asm; };
  auto needs = [](Inst* i) {
    return i->op == Op::VStore || i->op == Op::VAll || i->op == Op::VFirst || i->op == Op::VRed || i->op == Op::VExtract || i->op == Op::VLoaded ||
           (isVecTy(i->ty) && i->op != Op::VSplat && i->op != Op::Phi);
  };
  // a splat between may have set the length of whole registers
  bool splat = false;
  for (u32 k = at; k-- > 0;) {
    Inst* i = b->insts[k];
    if (i->dead)
      continue;
    splat |= i->op == Op::VSplat;
    if (!ends(i))
      continue;
    if (i->op == Op::VLen && (u32)i->imm == size && knownLanes(i) == n)
      return splat ? newVl(b, at, n, size) : i;
    break;
  }
  auto relies = [&](Block* x, u32 k) {
    for (; k < x->insts.n; k++)
      if (!x->insts[k]->dead && (ends(x->insts[k]) || needs(x->insts[k])))
        return !ends(x->insts[k]);
    return false;
  };
  if (relies(b, at))
    return nullptr;
  for (Block* x : f->blocks)
    if (relies(x, 0))
      return nullptr;
  return newVl(b, at, n, size);
}

Inst* Opt::newVl(Block* b, u32& at, u32 n, u32 size) {
  Inst* c = insertAt(b, at++, Op::Const, IT_W, f->loc);
  c->imm = n;
  Inst* vl = insertAt(b, at++, Op::VLen, IT_W, f->loc, c);
  vl->imm = size;
  vl->aux = 1;
  return vl;
}

// whether nothing between the first and the last of the accesses xs of one
// block, to n bytes from a on, keeps them from being one access
bool Opt::oneAccess(const Vec<Inst*>& xs, Inst* a, u32 n, u32& lo, u32& hi) {
  Block* b = xs[0]->bb;
  bool store = xs[0]->op == Op::Store || xs[0]->op == Op::VStore;
  lo = ~0u, hi = 0;
  for (Inst* x : xs) {
    if (x->bb != b)
      return false;
    lo = std::min(lo, indexOf(b, x));
    hi = std::max(hi, indexOf(b, x));
  }
  for (u32 k = lo; k <= hi; k++) {
    Inst* i = b->insts[k];
    bool own = false;
    for (Inst* x : xs)
      own |= x == i;
    if (i->dead || own)
      continue;
    if (isMemBarrier(i->op) || i->op == Op::SlotEnd || isVolatileMem(i))
      return false;
    bool st = i->op == Op::Store || i->op == Op::VStore;
    if ((st || (store && (i->op == Op::Load || i->op == Op::VLoad))) &&
        (st ? mayAlias(i->args[0], irAccessBytes(i), a, n, b) : mayAlias(a, n, i->args[0], irAccessBytes(i), b)))
      return false;
  }
  return true;
}

// the constants that the stores write to n adjacent bytes, as one vector from a global
bool Opt::constVec(const Vec<Inst*>& stores, u32 n, u8 ty) {
  Block* b = stores[0]->bb;
  Vec<u8> bytes;
  u32 at = 0, lo, hi;
  for (Inst* s : stores)
    for (u32 k = 0; k < s->size; k++)
      bytes.push((u8)((u64)s->args[1]->imm >> 8 * (M->bigEndian ? s->size - 1 - k : k)));
  if (!oneAccess(stores, stores[0]->args[0], n, lo, hi))
    return false;
  StrBuf name;
  name.put(".Lvec.");
  for (u8 c : bytes)
    name.put("0123456789abcdef"[c >> 4]).put("0123456789abcdef"[c & 15]);
  const u32 sym = name.intern();
  while (M->vecConsts.n <= sym)
    M->vecConsts.push(0u);
  u32& gi = M->vecConsts[sym];
  if (!gi) {
    Global& g = M->globals.add();
    g.name = sym;
    g.sect = Global::RODATA;
    g.align = g.size = n;
    g.data = std::move(bytes);
    if (M->escapes.n)
      M->escapes.push((u8)0);
    gi = M->globals.n;
  }
  for (Inst* s : stores)
    at = std::max(at, indexOf(b, s) + 1);
  const Loc loc = stores[0]->loc;
  Inst* a = insertAt(b, at++, Op::Global, IT_W, loc);
  a->imm = gi - 1;
  Inst* k = insertAt(b, at++, Op::Const, IT_W, loc);
  k->imm = n / laneBytes(ty);
  Inst* x = insertAt(b, at++, Op::VLoad, ty, loc, a, k);
  Inst* st = insertAt(b, at, Op::VStore, IT_VOID, loc, stores[0]->args[0], x);
  addArg(st, k);
  x->size = st->size = (u8)laneBytes(ty);
  x->tc = st->tc = TC_ANY;
  for (Inst* s : stores)
    kill(s);
  return true;
}

// A part of a slot that is loaded or stored as a vector and also copied in
// smaller parts (a structure's words or halves) is copied as that vector, in
// its lanes; so are the zeros or the one value repeated that initialize it, and
// the lanes of another vector.
bool Opt::wholeCopies() {
  if (!f->slots.n || M->vec.words || (M->vec.align && !M->vec.alignOpt))
    return false;
  struct Range {
    u32 slot;
    i64 off;
    Inst* i;
  };
  auto less = [](const Range& a, const Range& b) { return a.slot != b.slot ? a.slot < b.slot : a.off < b.off; };
  Vec<Range> vecs, parts, more;
  auto slotAt = [](Inst* i, Range& r) {
    Inst* s = addrBase(i->args[0], r.off);
    r.slot = (u32)s->imm;
    r.i = i;
    return s->op == Op::Slot;
  };
  Range r;
  for (Block* b : f->blocks)
    for (Inst* i : b->insts)
      if (!i->dead && (i->op == Op::VLoad || i->op == Op::VStore) && wholeVec(i) &&
          (!M->vec.bytes || i->args.back()->op == Op::Const) && slotAt(i, r)) {
        u8 ty = i->op == Op::VStore ? i->args[1]->ty : i->ty;
        if (i->size == laneBytes(ty) && !(i->op == Op::VLoad && !M->vec.casts && onlyCopied(i)))
          vecs.push(r);
      }
  if (!vecs.n)
    return false;
  slotEscapeAnalysis();
  bool any = false;
  auto zero = [](Inst* v) {
    v = v->op == Op::VSplat ? v->args[0] : v;
    return isC(v) && !v->imm;
  };
  auto address = [](Inst* x, i64& off) { return addrBase(x->args[0], off); };
  auto used = [](Inst* x) {
    bool any = x->op == Op::Store || x->op == Op::VStore;
    for (Inst* u : x->users)
      any |= u->op != Op::DbgValue;
    return any;
  };
  auto partOf = [&](Inst* x) {
    return used(x) && !x->dead && !x->vol && !x->imm &&
           (x->op == Op::Load || x->op == Op::Store ? !x->aux || (M->features & FT_MISALIGNED)
                                                    : wholeVec(x) && M->vec.bytes && x->args.back()->op == Op::Const);
  };
  // vector loads take any address
  auto source = [&](Inst* x) {
    Inst* l = x->args[1];
    if (l->op == Op::Bitcast)
      l = l->args[0];
    return x->op == Op::Store && l->op == Op::Load && partOf(l) && l->size == x->size ? l : copySource(x);
  };
  auto bytesOf = [&](Inst* x) { return x->op == Op::Load || x->op == Op::Store ? (u32)x->size : x->size * wholeVec(x); };
  Vec<Inst*> loads, stores;
  // the n bytes the loads read are written by the stores, both as vectors like v;
  // without loads: those of the vector from or a splat
  auto copy = [&](Inst* v, u32 n, Inst* from = nullptr) {
    u8 ty = v->op == Op::VStore ? v->args[1]->ty : v->ty;
    Block* b = stores[0]->bb;
    u32 lo, hi, slo, shi;
    if (!oneAccess(stores, stores[0]->args[0], n, slo, shi) || (loads.n && !oneAccess(loads, loads[0]->args[0], n, lo, hi)))
      return;
    // the address of the first part is there for all
    if (loads.n && loads[0]->args[0]->bb == loads[0]->bb && loads[0]->args[0]->op != Op::Phi &&
        indexOf(loads[0]->bb, loads[0]->args[0]) > lo)
      return;
    Block* lb = loads.n ? loads[0]->bb : b;
    if (lb != b && !M->vec.bytes)
      return;
    u32 size = from ? laneBytes(from->ty) : v->size, lanes = n / size;
    Inst *x = from, *vl;
    if (from) {
    } else if (loads.n) {
      if (!(vl = vlAt(lb, lo, lanes, v->size)))
        return;
      x = insertAt(lb, lo, Op::VLoad, ty, loads[0]->loc, loads[0]->args[0], vl);
      x->size = v->size;
      x->tc = TC_ANY;
    } else {
      Inst* z = b->insts[slo]->args[1];
      if (!(vl = vlAt(b, slo, lanes, v->size)))
        return;
      // before the length is set, or it is set again
      u32 k = indexOf(b, vl);
      bool before = z->op == Op::Const || zero(z) || z->bb != b || z->op == Op::Phi || indexOf(b, z) < k;
      if (!before)
        k = slo;
      if (z->op == Op::Const || zero(z)) {
        i64 c = z->op == Op::Const ? z->imm : 0;
        z = insertAt(b, k++, Op::Const, laneTy(ty), stores[0]->loc);
        z->imm = c;
      }
      x = insertAt(b, k++, Op::VSplat, ty, stores[0]->loc, z);
      if (!before && !M->vec.bytes)
        newVl(b, k, lanes, v->size);
    }
    u32 at = 0;
    for (Inst* s : stores)
      at = std::max(at, indexOf(b, s) + 1);
    any = true;
    if (!(vl = vlAt(b, at, lanes, size)))
      return;
    Inst* st = insertAt(b, at, Op::VStore, IT_VOID, stores[0]->loc, stores[0]->args[0], x);
    addArg(st, vl);
    st->size = (u8)size;
    st->tc = TC_ANY;
    for (Inst* i : {x, st})
      if ((i == st || (loads.n && !from)) && slotAt(i, r))
        more.push(r);
    for (Inst* s : stores)
      kill(s);
  };
  // each copy makes slots of words vectors, too
  for (; vecs.n; std::swap(vecs, more), more.clear()) {
    msort(vecs, less);
    u32 nv = 0;
    for (const Range& v : vecs)
      if (!nv || less(vecs[nv - 1], v))
        vecs[nv++] = v;
    vecs.n = nv;
    for (Block* b : f->blocks) {
      parts.clear();
      for (Inst* i : b->insts)
        if ((i->op == Op::Load || i->op == Op::Store || i->op == Op::VLoad || i->op == Op::VStore) && partOf(i) && slotAt(i, r))
          parts.push(r);
      if (!parts.n)
        continue;
      msort(parts, less);
      u32 p = 0;
      for (u32 k = 0; k < vecs.n; k++) {
        const Range& v = vecs[k];
        while (p < parts.n && less(parts[p], v))
          p++;
        if (p == parts.n)
          break;
        if (parts[p].slot != v.slot) {
          k = (u32)(std::lower_bound(vecs.begin(), vecs.end(), Range{parts[p].slot, INT64_MIN, nullptr}, less) - vecs.begin()) - 1;
          continue;
        }
        u32 n = v.i->size * wholeVec(v.i);
        for (bool st : {false, true}) {
          // the parts in order, each once
          Vec<Inst*> ps;
          i64 end = v.off;
          bool ok = true;
          for (u32 q = p; ok && q < parts.n && parts[q].slot == v.slot && parts[q].off < v.off + (i64)n; q++) {
            Inst* i = parts[q].i;
            if (i->dead || (i->op == Op::Store || i->op == Op::VStore) != st || (bytesOf(i) == n && (!M->vec.halves || i->op == Op::VLoad || i->op == Op::VStore)))
              continue;
            // lanes wider than a part may lie at addresses only parts are aligned for
            ok = parts[q].off == end && (bytesOf(i) >= v.i->size || (M->features & FT_MISALIGNED));
            end += bytesOf(i);
            ps.push(i);
          }
          if (!ok || end != v.off + (i64)n || !ps.n)
            continue;
          i64 a0, a;
          if (st) {
            loads.clear();
            stores.clear();
            u32 zeros = 0, same = 0, consts = 0, lanes = 0;
            i64 at = 0;
            Inst* v0 = ps[0]->args[1];
            u8 lane = laneTy(v.i->op == Op::VStore ? v.i->args[1]->ty : v.i->ty);
            for (Inst* i : ps) {
              Inst* l = i->args[1];
              stores.push(i);
              zeros += zero(l);
              consts += i->op == Op::Store && isC(l) && !isWideTy(l->ty);
              same += i->op == Op::Store && i->size == v.i->size && l->ty == lane &&
                      (l == v0 || (l->op == Op::Const && v0->op == Op::Const && l->imm == v0->imm));
              lanes += M->vec.casts && i->op == Op::Store && l->op == Op::VExtract && l->size == i->size && l->imm * l->size == at &&
                       v0->op == Op::VExtract && l->args[0] == v0->args[0];
              if (!isC(l) && (l = source(i)) && (!loads.n || (address(l, a) == address(loads[0], a0) && a - a0 == at)))
                loads.push(l);
              at += bytesOf(i);
            }
            if (lanes == ps.n) {
              copy(v.i, n, v0->args[0]);
              continue;
            }
            if (zeros == ps.n || same == ps.n)
              loads.clear();
            else if (consts == ps.n && M->vec.casts) {
              any |= constVec(ps, n, v.i->op == Op::VStore ? v.i->args[1]->ty : v.i->ty);
              continue;
            } else if (loads.n != ps.n)
              continue;
            copy(v.i, n);
            continue;
          }
          // every store of the first part leads a group
          u32 uses = 0;
          for (Inst* i : ps) {
            u32 c = 0;
            for (Inst* u : i->users)
              if (u->op != Op::DbgValue) {
                ok &= (u->op == Op::Store || u->op == Op::VStore) && partOf(u) && u->args[1] == i && source(u) == i && u->bb == b;
                c++;
              }
            ok &= c && (!uses || c == uses);
            uses = c;
          }
          if (!ok)
            continue;
          Vec<Inst*> firsts;
          for (Inst* u : ps[0]->users)
            if (u->op != Op::DbgValue)
              firsts.push(u);
          for (Inst* s0 : firsts) {
            loads.clear();
            stores.clear();
            Inst* q0 = address(s0, a0);
            i64 at = 0;
            for (Inst* i : ps) {
              loads.push(i);
              for (Inst* u : i->users)
                if (u->op != Op::DbgValue && address(u, a) == q0 && a - a0 == at) {
                  stores.push(u);
                  break;
                }
              at += bytesOf(i);
            }
            if (stores.n == ps.n)
              copy(v.i, n);
          }
        }
      }
    }
  }
  changed |= any;
  return any;
}

// whether a vector is stored to a slot
bool Opt::vecSlots() {
  i64 off;
  for (Block* b : f->blocks)
    for (Inst* i : b->insts)
      if (!i->dead && i->op == Op::VStore && addrBase(i->args[0], off)->op == Op::Slot)
        return true;
  return false;
}

// the lane whose value the low bytes of x are, of the vector that e takes it from
RIVR_NOINLINE static bool laneOf(const IRModule& M, Inst* x, Inst*& e, u32& lane) {
  u32 bits = 64, sh = 0;
  for (; x->op == Op::ZExt || x->op == Op::SExt; x = x->args[0])
    bits = std::min(bits, (u32)x->imm);
  if (x->op == Op::ShrL && Opt::isC(x->args[1]) && (u64)x->args[1]->imm < 64) {
    sh = (u32)x->args[1]->imm;
    x = x->args[0];
  }
  if (x->op != Op::VExtract)
    return false;
  u8 vt = x->args[0]->ty;
  u32 b = laneBytes(vt), n = x->size / b, k = sh / (8 * b);
  if (bits < 8 * b || sh % (8 * b) || k >= n || isFloatTy(x->ty) != isVecFloat(vt))
    return false;
  e = x;
  lane = (u32)x->imm * n + (M.bigEndian ? n - 1 - k : k);
  return true;
}

// adjacent f32 loaded only for splats are loaded as one vector, splats of its lanes
void Opt::splatLanes() {
  struct Elem {
    Inst *ld, *base;
    i64 off;
  };
  constexpr u32 S = 4, N = 16 / S;
  Vec<Elem> es;
  auto join = [&](Block* b) {
    msort(es, [](const Elem& x, const Elem& y) { return x.base != y.base ? x.base->id < y.base->id : x.off < y.off; });
    for (u32 j = 0; j + N <= es.n;) {
      u32 n = 1, at = indexOf(b, es[j].ld);
      while (n < N && es[j + n].base == es[j].base && es[j + n].off == es[j].off + (i64)(n * S))
        at = std::min(at, indexOf(b, es[j + n++].ld));
      if (n == N) {
        const Loc loc = es[j].ld->loc;
        Inst* a = addK(es[j].base, es[j].off, b, at, loc);
        Inst* v = insertAt(b, at++, Op::VLoad, IT_VF32, loc, a);
        v->size = S;
        addArg(v, constBefore(v, N, IT_W));
        at = indexOf(b, v) + 1;
        for (u32 k = 0; k < N; k++) {
          Inst* e = insertAt(b, at++, Op::VExtract, IT_F32, loc, v);
          e->size = S;
          e->imm = k;
          replace(es[j + k].ld, e);
        }
        changed = true;
      }
      j += n;
    }
    es.clear();
  };
  for (Block* b : f->blocks) {
    for (u32 j = 0; j < b->insts.n; j++) {
      Inst* i = b->insts[j];
      if (i->dead)
        continue;
      if (i->op == Op::Store || i->op == Op::VStore || isMemEffect(i->op)) {
        join(b);
        j = indexOf(b, i);
      }
      if (i->op != Op::Load || i->ty != IT_F32 || i->size != S || i->vol || i->aux || i->imm)
        continue;
      bool only = hasRealUser(i);
      for (Inst* u : i->users)
        only &= u->op == Op::DbgValue || (u->op == Op::VSplat && u->ty == IT_VF32);
      if (only) {
        Elem e{i, nullptr, 0};
        e.base = addrBase(i->args[0], e.off);
        es.push(e);
      }
    }
    join(b);
  }
}

// A sum that reads every lane of a vector is one reduction: of words modulo the
// lanes' width, of floats alone where they may be reassociated or in order (VC_OREDF).
void Opt::laneSums() {
  struct Leaf {
    Inst *use, *e;
    u32 arg, lane, vec;
  };
  struct Whole {
    Inst* e;
    u64 seen;
  };
  Vec<Leaf> leaves;
  Vec<Inst*> st;
  Vec<Whole> vs;
  for (Block* b : f->blocks)
    for (u32 j = 0; j < b->insts.n; j++) {
      Inst* r = b->insts[j];
      bool fl = r->op == Op::FAdd;
      if (r->dead || (r->op != Op::Add && !fl) || isVecTy(r->ty))
        continue;
      bool inner = false;
      for (Inst* u : r->users)
        inner |= u->op != Op::DbgValue && innerOf(r, u);
      if (inner)
        continue;
      leaves.clear();
      vs.clear();
      u32 bits = fl ? 0 : demand(r), other = 0;
      st.clear();
      st.push(r);
      // in the order of a chain's lanes, last first
      while (st.n) {
        Inst* n = st.back();
        st.pop();
        for (u32 k = 2; k-- > 0;) {
          Inst* a = n->args[k];
          Leaf l{n, nullptr, k, 0, 0};
          if (innerOf(a, r)) {
            st.push(a);
            continue;
          }
          if (!laneOf(*M, a, l.e, l.lane) || bits > 8 * laneBytes(l.e->args[0]->ty) || l.lane >= 64) {
            other++;
            continue;
          }
          u32 q = 0;
          while (q < vs.n && !(vs[q].e->args[0] == l.e->args[0] && (M->vec.bytes || (vs[q].e->args[1] == l.e->args[1] && vs[q].e->bb == l.e->bb))))
            q++;
          if (q == vs.n)
            vs.push(Whole{l.e, 0});
          if (vs[q].seen >> l.lane & 1) {
            other++;
            continue;
          }
          vs[q].seen |= 1ull << l.lane;
          l.vec = q;
          if (!M->vec.bytes && indexOf(l.e->bb, l.e) > indexOf(l.e->bb, vs[q].e))
            vs[q].e = l.e;
          leaves.push(l);
        }
      }
      auto whole = [&](const Whole& w) {
        u32 n = (u32)__builtin_popcountll(w.seen), bytes = n * laneBytes(w.e->args[0]->ty);
        if (n < 2 || w.seen != lowMask(n) || !(M->vec.caps[w.e->args[0]->ty - IT_V8] & VC_RED))
          return 0u;
        return (M->vec.bytes ? bytes == 16 || bytes == M->vec.bytes || (bytes == 32 && !fl) : knownLanes(w.e->args[1]) == n) ? n : 0u;
      };
      auto reduce = [&](Block* at, u32 p, const Whole& w, Inst* v, u32 n) {
        Inst* vl = M->vec.bytes ? nullptr : w.e->args[1];
        if (!vl) {
          vl = insertAt(at, p++, Op::Const, IT_W, r->loc);
          vl->imm = n;
        }
        Inst* s = insertAt(at, p, Op::VRed, r->ty, r->loc, v, vl);
        s->imm = (i64)r->op;
        return s;
      };
      if (fl) {
        u32 n = vs.n == 1 && !other ? whole(vs[0]) : 0;
        if (!n)
          continue;
        // (v0 + v1) + v2 ..: each sum takes the next lane
        bool order = true;
        for (u32 k = 0; k < leaves.n; k++)
          order &= leaves[k].lane == n - 1 - k || (n - 1 - k < 2 && leaves[k].lane < 2);
        for (Inst* s = r; order && (innerOf(s->args[0], r) || innerOf(s->args[1], r)); s = s->args[innerOf(s->args[0], r) ? 0 : 1])
          order = !(innerOf(s->args[0], r) && innerOf(s->args[1], r));
        u8 vt = vs[0].e->args[0]->ty;
        if (!M->assoc && !(order && M->vec.caps[vt - IT_V8] & VC_OREDF))
          continue;
        Block* at = M->vec.bytes ? b : vs[0].e->bb;
        u32 p = M->vec.bytes ? j : indexOf(at, vs[0].e) + 1;
        Inst* z = nullptr;
        if (!M->assoc) {
          z = insertAt(at, p++, Op::Const, r->ty, r->loc);
          z->imm = encodeFloat(r->ty, decodeFloat(IT_F64, (i64)(1ull << 63)));
        }
        Inst* s = reduce(at, p, vs[0], vs[0].e->args[0], n);
        if (z) {
          s->aux = 2;
          addArg(s, z);
        }
        replace(r, s);
        changed = true;
        continue;
      }
      // vectors of one kind are added first; the last use of their lanes takes the
      // reduction, the others zeros
      for (u32 q = 0; q < vs.n; q++) {
        u32 n = whole(vs[q]), last = 0;
        if (!n)
          continue;
        auto same = [&](const Whole& w) {
          return whole(w) == n && w.e->args[0]->ty == vs[q].e->args[0]->ty && (M->vec.bytes || (w.e->args[1] == vs[q].e->args[1] && w.e->bb == vs[q].e->bb));
        };
        Whole to = vs[q];
        Leaf* use = nullptr;
        for (Leaf& l : leaves)
          if (l.vec >= q && same(vs[l.vec])) {
            u32 at = indexOf(b, l.use);
            if (!use || at >= last) {
              use = &l;
              last = at;
            }
            if (!M->vec.bytes && indexOf(to.e->bb, vs[l.vec].e) > indexOf(to.e->bb, to.e))
              to = vs[l.vec];
          }
        Block* at = M->vec.bytes ? b : to.e->bb;
        u32 p = M->vec.bytes ? last : indexOf(at, to.e) + 1;
        Inst* v = vs[q].e->args[0];
        for (u32 k = q + 1; k < vs.n; k++)
          if (same(vs[k]))
            v = insertAt(at, p++, Op::Add, v->ty, r->loc, v, vs[k].e->args[0]);
        Inst* s = reduce(at, p, to, v, n);
        for (Leaf& l : leaves)
          if (l.vec >= q && same(vs[l.vec]))
            setArg(l.use, l.arg, &l == use ? s : insertAt(b, indexOf(b, l.use), Op::Const, IT_W, r->loc));
        for (u32 k = vs.n; k-- > q + 1;)
          if (same(vs[k]))
            vs[k].seen = 0;
        changed = true;
      }
      j = indexOf(b, r);
    }
}

// A slot, or each part of one, only loaded and stored as one whole vector
// becomes a value. Copies and zeros take the lane type of the other accesses,
// other types are casts (VecUnit::casts).
void Opt::promoteVectors() {
  u32 ns = f->slots.n;
  if (f->hasEh || trapsTouchSlots(f) || !ns)
    return;
  auto zero = [](Inst* v) { return v->op == Op::VSplat && isC(v->args[0]) && !v->args[0]->imm; };
  // the accesses of each slot, all of one size or none
  Vec<Vec<Inst*>> acc, ends;
  Vec<u32> size, slot;
  Vec<Inst*> addrs;
  size.resize(ns);
  ends.resize(ns);
  Vec<Vec<Inst*>> all;
  all.resize(ns);
  Vec<u32> place;  // by id, in the order of the blocks
  place.resize(f->nextId);
  u32 places = 0;
  for (Block* b : f->blocks)
    for (Inst* i : b->insts) {
      place[i->id] = places++;
      if (i->dead || (i->op != Op::Slot && i->op != Op::SlotEnd))
        continue;
      u32 s = (u32)i->imm;
      if (i->op == Op::SlotEnd) {
        ends[s].push(i);
        continue;
      }
      addrs.clear();
      addrs.push(i);
      for (u32 k = 0; k < addrs.n; k++) {
        Inst* p = addrs[k];
        for (Inst* u : p->users) {
          if (u->op == Op::DbgValue)
            continue;
          if (u->op == Op::Add && u->args[0] == p && isC(u->args[1])) {
            addrs.push(u);
            continue;
          }
          Inst* v = u->op == Op::VStore ? u->args[1] : u;
          u32 bytes = u->size * wholeVec(u);
          i64 off;
          addrBase(p, off);
          bool ok = bytes && u->args[0] == p && v != p && u->size == laneBytes(v->ty) && (!size[s] || size[s] == bytes) &&
                    off >= 0 && !(off % bytes) && off + bytes <= f->slots[s].size;
          size[s] = ok ? bytes : ~0u;
          all[s].push(u);
        }
      }
    }
  // one value for each part of that size, as many as half the registers hold
  Vec<u8> ty, bad;
  for (u32 s = 0; s < ns; s++) {
    if (!size[s] || size[s] == ~0u || f->slots[s].size / size[s] > std::max(M->vec.regs / 2u, 1u))
      continue;
    u32 first = acc.n;
    for (u32 n = f->slots[s].size / size[s]; n; n--) {
      acc.resize(acc.n + 1);
      slot.push(s);
      ty.push(0);
      bad.push(0);
    }
    for (Inst* u : all[s]) {
      i64 off;
      addrBase(u->args[0], off);
      u32 n = first + (u32)(off / size[s]);
      bool st = u->op == Op::VStore;
      Inst* v = st ? u->args[1] : u;
      acc[n].push(u);
      if ((M->vec.bytes && onlyCopied(v)) || (st && zero(v)))
        continue;
      bad[n] |= ty[n] && ty[n] != v->ty && !M->vec.casts;
      ty[n] = v->ty;
    }
  }
  Repair r(*this);
  Vec<Inst*> own;
  for (u32 n = 0; n < acc.n; n++) {
    u8 t = ty[n];
    bool ok = t && !bad[n];
    // the values of slots before may have become others
    for (Inst* a : acc[n]) {
      Inst* v = a->op == Op::VStore ? a->args[1] : a;
      ok = ok && (v->ty == t || M->vec.casts || (M->vec.bytes && onlyCopied(v)) || (v != a && zero(v)));
    }
    if (!ok)
      continue;
    u32 lanes = size[slot[n]] / laneBytes(t);
    auto retype = [&](Inst* x) {
      x->size = (u8)laneBytes(t);
      setArg(x, x->args.n - 1, constBefore(x, lanes, IT_W));
    };
    Block* entry = f->blocks[0];
    u32 at = 0;
    while (entry->insts[at]->op == Op::Arg)
      at++;
    Inst* k = insertAt(entry, at, Op::Const, laneTy(t), f->loc);
    Inst* none = insertAt(entry, at + 1, Op::VSplat, t, f->loc);
    addArg(none, k);
    for (Inst* a : acc[n]) {
      Inst* v = a->op == Op::VStore ? a->args[1] : a;
      if (v->ty == t)
        continue;
      if (v != a && zero(v)) {
        setArg(a, 1, none);
        continue;
      }
      if (!onlyCopied(v)) {
        if (v != a)
          setArg(a, 1, insertAt(a->bb, indexOf(a->bb, a), Op::VMach, t, a->loc, v));
        continue;
      }
      v->ty = t;
      retype(v);
      for (Inst* u : v->users)
        if (u->op == Op::VStore)
          retype(u);
    }
    r.reset(t);
    r.none = none;
    own.clear();
    for (const Vec<Inst*>* v : {&acc[n], &ends[slot[n]]})
      for (Inst* a : *v)
        if (!a->dead)
          own.push(a);
    msort(own, [&](Inst* a, Inst* b) { return place[a->id] < place[b->id]; });
    for (Inst* i : own)
      if (i->op != Op::VLoad)
        r.define(i->bb, i->op == Op::VStore ? i->args[1] : none);
    Inst* cur = nullptr;
    for (u32 q = 0; q < own.n; q++) {
      Inst* i = own[q];
      if (q && own[q - 1]->bb != i->bb)
        cur = nullptr;
      if (i->dead)
        continue;
      if (i->op != Op::VLoad) {
        cur = i->op == Op::VStore ? i->args[1] : none;
        if (i->op == Op::VStore)
          kill(i);
        continue;
      }
      Inst* v = cur ? cur : r.atEntry(i->bb);
      if (v->ty != i->ty)
        v = insertAt(i->bb, indexOf(i->bb, i), Op::VMach, i->ty, i->loc, v);
      r.subst(i, v);
      replace(i, v);
    }
    acc[n].clear();
    for (DbgVar& v : f->dbgVars)
      if (v.slot == (i32)slot[n])
        v.slot = -1;
    changed = true;
  }
  for (u32 n = 0, k; n < acc.n; n = k) {
    bool gone = true;
    for (k = n; k < acc.n && slot[k] == slot[n]; k++)
      gone &= !acc[k].n;
    if (!gone)
      continue;
    for (Inst* a : ends[slot[n]])
      kill(a);
    f->slots[slot[n]].size = 0;
    f->slots[slot[n]].align = 1;
  }
}

// an extension of a load that extends from no more bits (zero extension
// from fewer bits is both)
bool Opt::loadExtends(Inst* e) {
  Inst* a = e->args[0];
  if ((e->op != Op::SExt && e->op != Op::ZExt) || (a->op != Op::Load && a->op != Op::LoadTrap) || a->ty != IT_W)
    return false;
  u32 w = a->size * 8u;
  return w <= (u32)e->imm && (a->sign == (e->op == Op::SExt) || (!a->sign && w < (u32)e->imm));
}

// a load whose users read no more than its bytes zero extends, the plain
// form on every target; extensions it already does are removed first. One
// whose users read fewer bytes reads only those (the low end of the word:
// at its start little endian, its end big endian)
void Opt::narrowLoads() {
  for (Block* b : f->blocks)
    for (u32 k = 0; k < b->insts.n; k++) {
      Inst* i = b->insts[k];
      if (i->dead || (i->op != Op::Load && i->op != Op::LoadTrap) || i->ty != IT_W || !i->lowBits)
        continue;
      u32 n = 1;
      while (n * 8 < i->lowBits)
        n *= 2;
      // only where a mask or zero extension then goes (an x86 and of
      // memory with a narrower mask stays one instruction); NEVER shrink
      // byte width of LoadTrap (changes fault address/guard page semantics)
      bool gone = false;
      if (i->op == Op::Load)
        for (Inst* u : i->users) {
          if (u->dead)
            continue;
          gone |= u->op == Op::ZExt && (u32)u->imm >= 8 * n;
          for (u32 j = 0; j < 2 && u->op == Op::And; j++)
            gone |= u->args[j] == i && isC(u->args[1 - j]) && ((u64)u->args[1 - j]->imm & lowMask(8 * n)) == lowMask(8 * n);
        }
      if (i->op == Op::Load && !i->vol && n < i->size && gone) {
        if (M->bigEndian) {
          Inst* a = make(Op::Add, i->args[0], constBefore(i, i->size - n, IT_W), b, i->loc);
          k += 1;
          putAt(b, k++, a);
          setArg(i, 0, a);
        }
        i->size = (u8)n;
        i->sign = false;
        irEpoch++;
        memEpoch++;
        changed = true;
      }
      if (i->sign && i->lowBits <= i->size * 8u) {
        bool ext = false;
        for (Inst* u : i->users)
          ext |= !u->dead && loadExtends(u);
        if (!ext) {
          i->sign = false;
          i->zeroAbove = i->signBits = 0;
          irEpoch++;
          memEpoch++;
          changed = true;
        }
      } else if (!i->sign && !i->vol && i->size * 8u < M->wordBits && i->lowBits <= i->size * 8u) {
        bool sext = false, zext = false;
        for (Inst* u : i->users) {
          if (u->dead || u->op == Op::DbgValue)
            continue;
          sext |= u->op == Op::SExt && (u32)u->imm == i->size * 8u;
          zext |= u->op == Op::ZExt && (u32)u->imm == i->size * 8u;
        }
        if (sext && !zext) {
          i->sign = true;
          i->lowBits = 0;
          i->zeroAbove = i->signBits = 0;
          SmallVec<Inst*, 4> sx;
          for (Inst* u : i->users)
            if (!u->dead && u->op == Op::SExt && (u32)u->imm == i->size * 8u)
              sx.push(u);
          for (Inst* u : sx)
            replace(u, i);
          irEpoch++;
          memEpoch++;
          changed = true;
        }
      }
    }
}

RIVR_NOINLINE Inst* Opt::addrObjSlow(Inst* a) {
  if (aoEpoch != irEpoch) {
    if (aoSeen.n < f->nextId) {
      aoSeen.resize(f->nextId);
      aoVal.resize(f->nextId);
    }
    if (!++aoGen) {
      aoSeen.fill(0);
      aoGen = 1;
    }
    aoEpoch = irEpoch;
  }
  u32 n = aoSeen.n;
  if (a->id < n && aoSeen[a->id] == aoGen)
    return aoVal[a->id];
  Inst* r = addrObject(a);
  if (!r)
    r = privateOrigin(a);
  if (a->id < n) {
    aoVal[a->id] = r;
    aoSeen[a->id] = aoGen;
  }
  return r;
}

// The private object an address comes from where addrObject finds none: what
// replaced a load in its index after slotEscapeAnalysis could be an address
// for it, but the sum stays within the object. A tree without objects is
// kept as such for its parts, one too large to search may be of any object.
RIVR_NOINLINE Inst* Opt::privateOrigin(Inst* a) {
  constexpr u32 SHORT = 64;
  Vec<Inst*>& walk = aoWalk;
  walk.clear();
  walk.push(a);
  Inst* r = nullptr;
  bool none = true, any = false;
  for (u32 k = 0; k < walk.n && !r; k++)
    for (Inst* x : walk[k]->args) {
      bool known = x->id < aoSeen.n, object = x->op == Op::Slot || x->op == Op::Global;
      if (!object && x->op != Op::Add && x->op != Op::Sub && x->op != Op::Phi)
        continue;
      if (object || (known && aoSeen[x->id] == aoGen)) {
        Inst* o = object ? x : aoVal[x->id];
        none &= !o;
        any |= o == &anyObj;
        if (o && (privateObject(o) || (o->op == Op::Slot && slotPrivateAt((u32)o->imm, a->bb, false))))
          r = o;
        continue;
      }
      if (walk.n >= SHORT && !aoLeft) {
        none = false;
        any = true;
        break;
      }
      aoLeft -= walk.n >= SHORT;
      if (known) {
        aoSeen[x->id] = aoGen;
        aoVal[x->id] = nullptr;
      }
      walk.push(x);
    }
  for (u32 k = 1; k < walk.n && !none; k++)
    if (walk[k]->id < aoSeen.n)
      aoSeen[walk[k]->id] = 0;
  return r || !any ? r : &anyObj;
}

// a call that only uses slot s's address while it runs (no capture)
bool Opt::transientUse(Inst* u, u32 s) {
  if (u->op != Op::Call)
    return false;
  IRFunc* g = M->funcs[(u32)u->imm];
  // Legalization can expand an argument into several words.
  if (g->exported || (!g->blocks.n && !g->noCapture.n) || g->nparams != u->args.n)
    return false;
  auto& nc = g->noCapture;
  if (nc.n < g->nparams)
    nc.resize(g->nparams);
  bool found = false;
  for (u32 j = 0; j < u->args.n; j++) {
    Inst* o = addrObj(u->args[j]);
    if (o == &anyObj)
      return false;
    if (o && o->op == Op::Slot && (u32)o->imm == s) {
      if (!nc[j]) {
        if (g->blocks.n)
          for (Inst* a : g->blocks[0]->insts)
            if (!a->dead && a->op == Op::Arg && a->imm == j)
              nc[j] = !nc[j] && !a->aux && a->ty == IT_W && !addressEscapes(a, nullptr, M) ? 1 : 2;
        if (!nc[j])
          nc[j] = 2;
      }
      if (nc[j] != 1)
        return false;
      found = true;
    }
  }
  return found;
}

void Opt::slotEscapeAnalysis() {
  if (escEpoch == memEpoch && escCfgEpoch == f->cfgEpoch)
    return;
  u32 ns = f->slots.n, nb = f->blocks.n;
  for (u32 k = 0; k < nb; k++)
    f->blocks[k]->id = k;
  slotEscapes.resize(ns);
  if (ns)
    slotEscapes.fill(0);
  if (globalEscapes.n < M->globals.n)
    globalEscapes.resize(M->globals.n);
  if (!++globalEscSeq) {
    globalEscapes.fill(0);
    globalEscSeq = 1;
  }
  globalEscGen = globalEscSeq;
  slotBit.resize(ns);
  if (ns)
    slotBit.fill(-1);
  slotReachW = 0;
  static thread_local Vec<Vec<Inst*>> esc;
  if (esc.n < ns)
    esc.resize(ns);
  for (u32 s = 0; s < ns; s++)
    esc[s].n = 0;
  bool anySlotEsc = false;
  for (Block* b : f->blocks)
    for (Inst* i : b->insts) {
      if (i->dead)
        continue;
      if (ns && i->op == Op::Slot && addressEscapes(i, &esc[(u32)i->imm])) {
        slotEscapes[(u32)i->imm] = 1;
        anySlotEsc = true;
      } else if (i->op == Op::Global && globalPrivate((u32)i->imm) && addressEscapes(i)) {
        globalEscapes[(u32)i->imm] = globalEscGen;
      }
    }
  if (anySlotEsc) {
    static thread_local Vec<u32> cands;
    cands.clear();
    struct LocalUse {
      u32 slot, block;
    };
    static thread_local Vec<LocalUse> local;
    local.clear();
    Block* entry = f->blocks[0];
    for (u32 s = 0; s < ns; s++) {
      if (!slotEscapes[s])
        continue;
      bool fromEntry = false;
      u32 n = 0;
      for (Inst* u : esc[s])
        if (transientUse(u, s))
          local.push(LocalUse{s, u->bb->id});
        else {
          fromEntry |= u->bb == entry;
          esc[s][n++] = u;
        }
      esc[s].n = n;
      if (!fromEntry)
        cands.push(s);
    }
    if (cands.n == 1) {
      static thread_local Vec<Block*> work;
      work.reserve(nb);
      u32 s = cands[0];
      slotReachW = 1;
      slotBit[s] = 0;
      slotReachBits.assign(2 * nb, 0);
      u64* rp = slotReachBits.p;
      Block** wp = work.p;
      u32 wn = 0;
      for (Inst* u : esc[s])
        if (!rp[u->bb->id]) {
          rp[u->bb->id] = 1;
          wp[wn++] = u->bb;
        }
      while (wn) {
        Block* b = wp[--wn];
        Block** sp = b->succs.p;
        u32 sn = b->succs.n;
        auto reach = [&](Block* x) {
          if (!rp[x->id]) {
            rp[x->id] = 1;
            wp[wn++] = x;
          }
        };
        for (u32 k = 0; k < sn; k++)
          reach(sp[k]);
        if (Block* x = f->padOf(b))
          reach(x);
      }
      trimVec(work);
    } else if (cands.n > 1) {
      // bit-parallel forward reachability over all escaping slots at once: a
      // block reaches what its predecessors do, in reverse postorder (then the
      // blocks entry does not reach) until nothing changes, a pass per loop level
      u32 K = cands.n, W = (K + 63) / 64;
      slotReachW = W;
      slotReachBits.assign(2 * nb * W, 0);
      u64* rp = slotReachBits.p;
      for (u32 j = 0; j < K; j++) {
        slotBit[cands[j]] = (i32)j;
        u64 bit = 1ull << (j & 63);
        u32 w = j >> 6;
        for (Inst* u : esc[cands[j]])
          rp[u->bb->id * W + w] |= bit;
      }
      static thread_local Vec<Block*> ord;
      static thread_local Vec<u8> inOrd;
      ord.clear();
      inOrd.assign(nb, 0);
      for (Block* b : irRPO(f)) {
        inOrd[b->id] = 1;
        ord.push(b);
      }
      for (Block* b : f->blocks)
        if (!inOrd[b->id])
          ord.push(b);
      for (bool ch = true; ch;) {
        ch = false;
        for (Block* b : ord) {
          auto join = [&](Block* to, Block* from) {
            u64* rt = rp + to->id * W;
            const u64* rq = rp + from->id * W;
            for (u32 w = 0; w < W; w++) {
              u64 nv = rt[w] | rq[w];
              if (nv != rt[w]) {
                rt[w] = nv;
                ch = true;
              }
            }
          };
          for (Block* p : b->preds)
            join(b, p);
          if (Block* x = f->padOf(b))
            join(x, b);
        }
      }
      trimVec(ord);
      trimVec(inOrd);
    }
    // A noncapturing call can still read and write its arguments in this block.
    for (LocalUse u : local) {
      i32 bit = slotBit[u.slot];
      if (bit >= 0)
        slotReachBits[(nb + u.block) * slotReachW + ((u32)bit >> 6)] |= 1ull << (bit & 63);
    }
    trimVec(cands);
    trimVec(local);
  }
  trimNestedVec(esc, 64, 1024);
  escEpoch = memEpoch;
  escCfgEpoch = f->cfgEpoch;
  aoEpoch = 0;
  aoLeft = 64 * f->realIds;
}

// no escaping use of slot s leads to block b: its address is not out yet,
// with calls neither for a call in b
RIVR_NOINLINE bool Opt::slotPrivateAt(u32 s, Block* b, bool calls) {
  if (s >= slotEscapes.n)
    return false;
  if (!slotEscapes[s])
    return true;
  i32 bit = slotBit[s];
  if (bit < 0)
    return false;
  u32 half = slotReachBits.n / 2;
  // a block since put on an edge is as the one before it
  if (!calls && b->id * slotReachW >= half && b->preds.n == 1)
    b = b->preds[0];
  u32 idx = b->id * slotReachW + ((u32)bit >> 6);
  return idx < half && !((slotReachBits[idx] | (calls ? slotReachBits[half + idx] : 0)) >> (bit & 63) & 1);
}

// A loop's value loaded for its next pass: the uses of this pass's value move
// before the load where they can, so both share a register without a copy.
void Opt::phiUsesFirst() {
  Vec<u32> at;  // by id: the position in b after its load, 0: before it
  Vec<Inst*> out;
  for (Block* b : f->blocks)
    for (u32 q = 0; q < b->insts.n && b->insts[q]->op == Op::Phi; q++) {
      Inst* p = b->insts[q];
      Inst* d = nullptr;
      for (Inst* a : p->args)
        if (a->op == Op::Load && a->bb == b)
          d = a;
      if (!d || d->vol)
        continue;
      u32 x = indexOf(b, d);
      at.assign(f->nextId, 0);
      for (u32 k = x; k < b->insts.n; k++)
        at[b->insts[k]->id] = k;
      bool ok = true, any = false;
      for (Inst* u : p->users) {
        if (u->op == Op::DbgValue || (u->bb == b && u->op != Op::Phi && !at[u->id]))
          continue;
        ok &= u->bb == b && isPure(u) && u->op != Op::Load && u->op != Op::VLoad && u->op != Op::Phi;
        for (Inst* a : u->args)
          ok &= a->bb != b || a->op == Op::Phi || !at[a->id];
        any = true;
      }
      if (!ok || !any)
        continue;
      out.clear();
      for (u32 pass = 0; pass < 2; pass++)
        for (u32 k = x; k < b->insts.n; k++) {
          Inst* i = b->insts[k];
          bool use = false;
          for (Inst* a : i->args)
            use |= a == p;
          if ((use && i->op != Op::DbgValue) == !pass)
            out.push(i);
        }
      for (u32 k = 0; k < out.n; k++)
        b->insts[x + k] = out[k];
      memEpoch++;
    }
}

// An indirect call's target is loaded before unrelated work of its block:
// a mispredicted call waits for the target, so its loads issue first.
void Opt::earlyCallTargets() {
  Vec<u32> in;  // by id: the call whose target's slice it is in
  Vec<Inst*> slice, rest;
  u32 n = 0;
  for (Block* b : f->blocks)
    for (u32 c = 0; c < b->insts.n; c++) {
      Inst* call = b->insts[c];
      if (call->op != Op::CallInd || call->args[0]->bb != b || call->args[0]->op != Op::Load)
        continue;
      if (!n++) {
        slotEscapeAnalysis();
        in.assign(f->nextId, 0);
      }
      in[call->args[0]->id] = n;
      slice.clear();
      rest.clear();
      u32 p = c;
      for (; p > 0; p--) {
        Inst* i = b->insts[p - 1];
        // arguments and call results stay where they are read (a pure op of
        // the slice may become a call)
        if (i->op == Op::Phi || i->op == Op::Arg || i->op == Op::CallRes)
          break;
        if (in[i->id] == n && isPure(i)) {
          for (Inst* a : i->args)
            in[a->id] = n;
          slice.push(i);
          continue;
        }
        bool stop = in[i->id] == n || isVolatileMem(i) || (effect(i) && i->op != Op::Store);
        for (u32 k = 0; k < slice.n && !stop && i->op == Op::Store; k++)
          stop = (slice[k]->op == Op::Load || slice[k]->op == Op::VLoad) &&
                 mayAlias(i->args[0], irAccessBytes(i), slice[k]->args[0], irAccessBytes(slice[k]), b, i->tc, slice[k]->tc);
        if (stop)
          break;
        rest.push(i);
      }
      // both were collected backwards
      for (u32 k = slice.n; k-- > 0;)
        b->insts[p++] = slice[k];
      for (u32 k = rest.n; k-- > 0;)
        b->insts[p++] = rest[k];
    }
  if (n)
    memEpoch++;
}

// an object no pointer of other code or of unknown origin can reach
bool Opt::privateObject(Inst* obj) {
  if (!obj || obj == &anyObj)
    return false;
  if (obj->op == Op::Slot)
    return obj->imm < slotEscapes.n && !slotEscapes[(u32)obj->imm];
  return globalPrivate((u32)obj->imm);
}

// whether a store of n bytes at address s (n 0: unknown) may write the
// bytes a load of m bytes at address l reads
// at: the store's block, for slots private only before their escape
RIVR_NOINLINE bool Opt::mayAlias(Inst* s, u32 n, Inst* l, u32 m, Block* at, u8 cs, u8 cl) {
  Inst *os = addrObj(s), *ol = addrObj(l);
  if (readOnlyObject(*M, ol))
    return false;
  if (os != &anyObj && ol != &anyObj && distinctObjects(os, ol))
    return false;
  if (at && !os && ol && ol->op == Op::Slot && slotPrivateAt((u32)ol->imm, at))
    return false;
  if (at && !ol && os && os->op == Op::Slot && slotPrivateAt((u32)os->imm, at))
    return false;
  if ((!os && ol && privateObject(ol)) || (!ol && os && privateObject(os)))
    return false;
  i64 ds, dl;
  Inst *bs = addrBase(s, ds), *bl = addrBase(l, dl);
  if (sameObject(bs, bl))
    return constOffsetsOverlap(*M, ds, n, dl, m);
  if (n && m && isC(bs) && isC(bl)) {
    u64 mask = lowMask(M->ptrBits);
    u64 a = ((u64)bs->imm + (u64)ds) & mask, b = ((u64)bl->imm + (u64)dl) & mask;
    return (((a - b) & mask) < (u64)m) || (((b - a) & mask) < (u64)n);
  }
  ScaledAddr sa = decomposeScaledAddr(s, true), la = decomposeScaledAddr(l, true);
  if (sa.idx && sa.idx == la.idx && sa.sh == la.sh && sameObject(sa.base, la.base))
    return constOffsetsOverlap(*M, sa.off, n, la.off, m);
  Inst *rs, *rl;
  i64 loS, hiS, loL, hiL;
  if (addrRange(s, n, rs, loS, hiS) && addrRange(l, m, rl, loL, hiL) && sameObject(rs, rl))
    return constOffsetsOverlap(*M, loS, (u32)(hiS - loS), loL, (u32)(hiL - loL));
  // symbolic difference: same base/IV differing by a non-zero scaled stride
  // (e.g. data[i] vs data[i + 2*dual] with dual > 0)
  if (n && m && at && domEpoch == f->cfgEpoch) {
    Inst *ps = bs, *pl = bl;
    i64 os = ds, ol = dl;
    // peel matching same-step induction phis in the same header
    if (ps->op == Op::Phi && pl->op == Op::Phi && ps->bb == pl->bb && ps->args.n == 2 && pl->args.n == 2) {
      auto stepOf = [](Inst* phi, Inst* arg) -> Inst* {
        if (arg->op != Op::Add)
          return nullptr;
        return arg->args[0] == phi ? arg->args[1] : arg->args[1] == phi ? arg->args[0]
                                                                        : nullptr;
      };
      for (u32 k = 0; k < 2; k++) {
        Inst *st1 = stepOf(ps, ps->args[k]), *st2 = stepOf(pl, pl->args[k]);
        if (st1 && st1 == st2) {
          i64 d1, d2, nos, nol;
          Inst *nps = addrBase(ps->args[1 - k], d1), *npl = addrBase(pl->args[1 - k], d2);
          if (!__builtin_add_overflow(os, d1, &nos) && !__builtin_add_overflow(ol, d2, &nol)) {
            ps = nps;
            pl = npl;
            os = nos;
            ol = nol;
          }
          break;
        }
      }
    }
    // peel a shared addend (e.g. (a + idx) vs (b + idx))
    bool inb = false;
    for (u32 depth = 0; depth < 4 && ps->op == Op::Add && pl->op == Op::Add; depth++)
      if (ps->args[1] == pl->args[1]) {
        inb |= ps->ptr && pl->ptr;
        ps = ps->args[0];
        pl = pl->args[0];
      } else if (ps->args[0] == pl->args[0]) {
        inb |= ps->ptr && pl->ptr;
        ps = ps->args[1];
        pl = pl->args[1];
      } else if (ps->args[0] == pl->args[1]) {
        inb |= ps->ptr && pl->ptr;
        ps = ps->args[1];
        pl = pl->args[0];
      } else if (ps->args[1] == pl->args[0]) {
        inb |= ps->ptr && pl->ptr;
        ps = ps->args[0];
        pl = pl->args[1];
      } else
        break;
    Inst* diff = nullptr;
    i64 da = os, db = ol;
    u32 na = n, nb = m;
    u64 commonScale = 1;
    {
      Inst *ts = ps, *tl = pl;
      i64 tas = da, tbl = db;
      u64 scs = 1, scl = 1;
      __int128 lo = -((__int128)1 << (M->wordBits - 2)), hi = ((__int128)1 << (M->wordBits - 2)) - 1;
      auto peelScale = [&](Inst*& p, i64& off, u64& sc) {
        for (;;) {
          u64 f = 0;
          if (p->op == Op::Shl && isC(p->args[1]) && p->args[1]->imm > 0 && p->args[1]->imm <= 8 &&
              (u32)p->args[1]->imm < M->wordBits)
            f = 1ull << (u32)p->args[1]->imm;
          else if (p->op == Op::Mul && isC(p->args[1]) && p->args[1]->imm > 1 && p->args[1]->imm < (1ll << 32))
            f = (u64)p->args[1]->imm;
          else
            break;
          __int128 nsc = (__int128)sc * f;
          if (nsc >= ((__int128)1 << 32) || nsc >= ((__int128)1 << (M->wordBits - 1)))
            break;
          Inst* q = p->args[0];
          if (q->op == Op::Add && isC(q->args[1])) {
            __int128 add = (__int128)q->args[1]->imm * nsc;
            if (add < lo || add > hi)
              break;
            i64 next;
            if (__builtin_add_overflow(off, (i64)add, &next))
              break;
            off = next;
            q = q->args[0];
          }
          sc = (u64)nsc;
          p = q;
        }
      };
      peelScale(ts, tas, scs);
      peelScale(tl, tbl, scl);
      if (scs > 1 && scs == scl) {
        commonScale = scs;
        ps = ts;
        pl = tl;
        da = tas;
        db = tbl;
      }
    }
    if (ps == pl) {
      u64 wm = lowMask(M->ptrBits);
      return (((u64)(da - db)) & wm) < nb || (((u64)(db - da)) & wm) < na;
    }
    Inst* diffAdd = nullptr;
    if (ps->op == Op::Add && (ps->args[0] == pl || ps->args[1] == pl)) {
      diff = ps->args[0] == pl ? ps->args[1] : ps->args[0];
      diffAdd = ps;
    } else if (pl->op == Op::Add && (pl->args[0] == ps || pl->args[1] == ps)) {
      diff = pl->args[0] == ps ? pl->args[1] : pl->args[0];
      diffAdd = pl;
      std::swap(da, db);
      std::swap(na, nb);
    }
    if (diff) {
      Inst* k = nullptr;
      u64 stride = 0;
      if (commonScale > 1) {
        k = diff;
        stride = commonScale;
      } else if (diff->op == Op::Shl && isC(diff->args[1]) && diff->args[1]->imm > 0 && diff->args[1]->imm < 32) {
        k = diff->args[0];
        stride = 1ull << (u32)diff->args[1]->imm;
      } else if (diff->op == Op::Mul && isC(diff->args[1]) && diff->args[1]->imm > 0 && diff->args[1]->imm < (1ll << 32)) {
        k = diff->args[0];
        stride = (u64)diff->args[1]->imm;
      }
      if (k && stride && (__int128)db + nb - da <= (__int128)stride) {
        u32 W = M->wordBits;
        u64 wmask = lowMask(W);
        auto clampMin = [](u64& a, u64 b) {
          if (b < a)
            a = b;
        };
        auto upperBound = [&](Inst* v, bool nonNeg) -> u64 {
          u64 hi = wmask;
          if (isC(v))
            return (u64)v->imm & wmask;
          u32 bw = bounds(v).u;
          if (bw < W)
            clampMin(hi, (1ull << bw) - 1);
          if (v->op == Op::ZExt && v->imm > 0 && v->imm < W)
            clampMin(hi, (1ull << (u32)v->imm) - 1);
          if (nonNeg && v->op == Op::SExt && v->imm > 1 && v->imm < W)
            clampMin(hi, (1ull << ((u32)v->imm - 1)) - 1);
          if (v->op == Op::And && isC(v->args[1]))
            clampMin(hi, (u64)v->args[1]->imm & wmask);
          if (v->op == Op::ShrL && isC(v->args[1]) && v->args[1]->imm > 0 && v->args[1]->imm < W)
            clampMin(hi, (1ull << (W - (u32)v->args[1]->imm)) - 1);
          if (nonNeg && v->op == Op::ShrA && isC(v->args[1]) && v->args[1]->imm > 0 && v->args[1]->imm < W - 1)
            clampMin(hi, (1ull << (W - 1 - (u32)v->args[1]->imm)) - 1);
          return hi;
        };
        // prove k >= 1 and an upper bound maxK so k * stride cannot wrap mod 2^W
        bool pos = isC(k) && k->imm >= 1 && (u64)k->imm <= (1ull << (W - 1)) - 1;
        // a doubling recurrence phi(c0, shl(phi, s)) with positive constant c0, s
        // stays >= 1 if every shift is guarded below the overflow threshold
        u32 pow2Shift = 0;
        Inst* pow2Step = nullptr;
        if (k->op == Op::Phi && k->args.n == 2 && (stride & (stride - 1)) == 0 && stride <= 256) {
          for (u32 pi = 0; pi < 2; pi++) {
            Inst *init = k->args[pi], *step = k->args[1 - pi];
            if (isC(init) && init->imm >= 1 && (u64)init->imm <= 64 && step->op == Op::Shl && step->args[0] == k &&
                isC(step->args[1]) && step->args[1]->imm >= 1 && step->args[1]->imm < 8) {
              pow2Shift = (u32)step->args[1]->imm;
              pow2Step = step;
              break;
            }
          }
        }
        u64 maxK = wmask, maxStepS = wmask, maxStepU = wmask;
        for (Block* cur = at; cur;) {
          i32 pid = idom[cur->id];
          if (pid < 0 || (u32)pid == cur->id)
            break;
          Block* p = f->blocks[(u32)pid];
          Inst* t = p->term();
          if (t && t->op == Op::CondBr && t->tgt[0] != t->tgt[1]) {
            auto edgeDom = [&](Block* tgt) {
              if (tgt == p || !dominates(tgt, at) || !dominates(p, tgt))
                return false;
              for (Block* q : tgt->preds)
                if (q != p && !dominates(tgt, q))
                  return false;
              return true;
            };
            bool onTrue = edgeDom(t->tgt[0]);
            bool onFalse = !onTrue && edgeDom(t->tgt[1]);
            bool domStep = pow2Step && (onTrue || onFalse) && dominates(onTrue ? t->tgt[0] : t->tgt[1], pow2Step->bb);
            auto clampS = [&](u64 b) {
              clampMin(maxK, b);
              if (domStep)
                clampMin(maxStepS, b);
            };
            auto clampU = [&](u64 b) {
              clampMin(maxK, b);
              if (domStep)
                clampMin(maxStepU, b);
            };
            Inst* c = t->args[0];
            if (!c->imm) {
              if (onTrue) {
                if ((c->op == Op::LtS && c->args[1] == k && isC(c->args[0]) && c->args[0]->imm >= 0) ||
                    (c->op == Op::LeS && c->args[1] == k && isC(c->args[0]) && c->args[0]->imm >= 1))
                  pos = true;
                else if (c->op == Op::LtS && c->args[0] == k) {
                  if (isC(c->args[1]) && c->args[1]->imm >= 1)
                    clampS((u64)(c->args[1]->imm - 1));
                  else if (!isC(c->args[1])) {
                    u64 ub = upperBound(c->args[1], true);
                    if (ub >= 1)
                      clampS(ub - 1);
                  }
                } else if (c->op == Op::LeS && c->args[0] == k) {
                  if (isC(c->args[1]) && c->args[1]->imm >= 0)
                    clampS((u64)c->args[1]->imm);
                  else if (!isC(c->args[1]))
                    clampS(upperBound(c->args[1], true));
                } else if (c->op == Op::LtU && c->args[0] == k) {
                  u64 ub = upperBound(c->args[1], false);
                  if (ub >= 1)
                    clampU(ub - 1);
                } else if (c->op == Op::LeU && c->args[0] == k)
                  clampU(upperBound(c->args[1], false));
              } else if (onFalse) {
                if ((c->op == Op::LeS && c->args[0] == k && isC(c->args[1]) && c->args[1]->imm >= 0) ||
                    (c->op == Op::LtS && c->args[0] == k && isC(c->args[1]) && c->args[1]->imm >= 1))
                  pos = true;
                else if (c->op == Op::LeS && c->args[1] == k) {
                  if (isC(c->args[0]) && c->args[0]->imm >= 1)
                    clampS((u64)(c->args[0]->imm - 1));
                  else if (!isC(c->args[0])) {
                    u64 ub = upperBound(c->args[0], true);
                    if (ub >= 1)
                      clampS(ub - 1);
                  }
                } else if (c->op == Op::LtS && c->args[1] == k) {
                  if (isC(c->args[0]) && c->args[0]->imm >= 0)
                    clampS((u64)c->args[0]->imm);
                  else if (!isC(c->args[0]))
                    clampS(upperBound(c->args[0], true));
                } else if (c->op == Op::LeU && c->args[1] == k) {
                  u64 ub = upperBound(c->args[0], false);
                  if (ub >= 1)
                    clampU(ub - 1);
                } else if (c->op == Op::LtU && c->args[1] == k)
                  clampU(upperBound(c->args[0], false));
              }
            }
          }
          cur = p;
        }
        if (pow2Shift && (maxStepS < (1ull << (W - 1 - pow2Shift)) || maxStepU < (1ull << (W - pow2Shift))))
          pos = true;
        if (pos) {
          clampMin(maxK, (1ull << (W - 1)) - 1);
          clampMin(maxK, upperBound(k, true));
          if (pow2Shift && (inb || (diffAdd && diffAdd->ptr)))
            clampMin(maxK, ((1ull << (W - 1)) - 1) / stride);
          if ((__int128)maxK * stride + da + na - db <= ((__int128)1 << M->ptrBits))
            return false;
        }
      }
    }
  }
  return classesAlias(*M, cs, cl) && !restrictApart(*M, s, l);
}

bool Opt::sameVl(Inst* a, Inst* b) {
  return a == b || (knownLanes(a) && knownLanes(a) == knownLanes(b));
}

// the value a load of l's size reads where store s wrote v: v itself for
// word, float and matching vector accesses, else extended like the load;
// null if the types differ. The load becomes the extension in place.
RIVR_NOINLINE bool Opt::forwards(Inst* l, Inst* s) {
  Inst* v = s->args[1];
  if (l->op == Op::VLoad) {
    if (s->size != l->size || !sameAddr(s->args[0], l->args[0]))
      return false;
    if (s->op != Op::VStore || s->args.n != 3 || l->args.n != 2 || s->imm || l->imm)
      return false;
    if ((s->aux != 0 && s->aux != 2) || (l->aux != 0 && l->aux != 2))
      return false;
    if (l->ty != v->ty || l->size != laneBytes(l->ty) || !sameVl(s->args[2], l->args[1]))
      return false;
    return s->bb == l->bb || (M->vec.bytes && isC(s->args[2]));
  }
  if (l->op != Op::Load)
    return false;
  if (s->op == Op::VStore) {
    u32 vn = wholeVec(s);
    if (!vn || l->ty != IT_W || !l->size || l->size > 8 || s->size != laneBytes(v->ty))
      return false;
    u32 vbytes = vn * s->size;
    i64 soff = 0, loff = 0, lend = 0, send = 0;
    Inst *sb = addrBase(s->args[0], soff), *lb = addrBase(l->args[0], loff);
    if (!sameAddr(sb, lb) || soff > loff || __builtin_add_overflow(loff, (i64)l->size, &lend) ||
        __builtin_add_overflow(soff, (i64)vbytes, &send) || lend > send)
      return false;
    if (v->op == Op::VSplat && v->ty == IT_V8 && isC(v->args[0]))
      return true;
    if (v->op == Op::VLoad && wholeVec(v) == vn && v->size == s->size) {
      i64 goff = 0;
      Inst* gb = addrBase(v->args[0], goff);
      if (gb->op == Op::Global && (u32)gb->imm < M->globals.n && goff >= 0) {
        const Global& g = M->globals[(u32)gb->imm];
        u64 start = 0;
        return g.sect == Global::RODATA && !g.undef && !g.refs.n &&
               !__builtin_add_overflow((u64)goff, (u64)(loff - soff), &start) &&
               start <= g.data.n && l->size <= g.data.n - start;
      }
    }
    return false;
  }
  if (s->op != Op::Store)
    return false;
  if (s->size == l->size && sameAddr(s->args[0], l->args[0])) {
    if (isFloatTy(l->ty) || isFloatTy(v->ty)) {
      if (l->ty == v->ty)
        return true;
      u8 fty = isFloatTy(l->ty) ? l->ty : v->ty;
      u8 ity = isFloatTy(l->ty) ? v->ty : l->ty;
      return ity == IT_W && floatBits(fty) == s->size * 8u && s->size * 8u <= M->wordBits;
    }
    return l->ty == IT_W && v->ty == IT_W;
  }
  if (l->ty != IT_W || v->ty != IT_W || s->size <= l->size || !l->size)
    return false;
  i64 soff = 0, loff = 0;
  Inst *sb = addrBase(s->args[0], soff), *lb = addrBase(l->args[0], loff);
  i64 lend = 0, send = 0;
  return sameAddr(sb, lb) && soff <= loff && !__builtin_add_overflow(loff, (i64)l->size, &lend) &&
         !__builtin_add_overflow(soff, (i64)s->size, &send) && lend <= send;
}

// the load that store x copies unchanged, if it does
Inst* Opt::copySource(Inst* x) {
  Inst* l = x->args[1];
  if (l->vol || l->size != x->size)
    return nullptr;
  if (x->op == Op::Store)
    return l->op == Op::Load && !l->aux && !l->imm ? l : nullptr;
  return l->op == Op::VLoad && wholeVec(x) && wholeVec(l) && l->size == laneBytes(l->ty) && wholeVec(l) == wholeVec(x) ? l : nullptr;
}

// the lanes of a plain vector load or store of a known number of them, or 0
u32 Opt::wholeVec(Inst* i) {
  bool plain = (i->op == Op::VLoad || i->op == Op::VStore) && !i->vol && !i->imm && (i->aux == 0 || i->aux == 2) &&
               i->args.n == (i->op == Op::VLoad ? 2 : 3);
  return plain ? knownLanes(i->args.back()) : 0;
}

// A vector load of what store s wrote in lanes of another type: the stores that only
// copy it write what s wrote, in its form. True if the load has no other use.
RIVR_NOINLINE bool Opt::forwardCopies(Inst* l, Inst* s) {
  if (!M->vec.bytes || l->op != Op::VLoad || s->op != Op::VStore || !wholeVec(l) || !wholeVec(s) || l->size != laneBytes(l->ty) ||
      l->size * wholeVec(l) != s->size * wholeVec(s) || !sameAddr(s->args[0], l->args[0]))
    return false;
  u32 left = 0;
  Vec<Inst*> copies;
  for (Inst* u : l->users)
    if (u->op == Op::VStore && u->args[1] == l && wholeVec(u) == wholeVec(l) && u->size == l->size)
      copies.push(u);
    else
      left += u->op != Op::DbgValue;
  for (Inst* u : copies) {
    setArg(u, 1, s->args[1]);
    setArg(u, 2, s->args[2]);
    u->size = s->size;
    u->sign = s->sign;
    u->noOvf = s->noOvf;
    changed = true;
  }
  return copies.n && !left;
}

RIVR_NOINLINE bool Opt::forwardStore(Inst* l, Inst* s) {
  Inst* v = s->args[1];
  if (!forwards(l, s))
    return false;
  if (l->op == Op::VLoad) {
    replace(l, v);
    return true;
  }
  if (s->op == Op::VStore) {
    i64 soff = 0, loff = 0;
    addrBase(s->args[0], soff);
    addrBase(l->args[0], loff);
    u64 val = 0;
    if (v->op == Op::VSplat) {
      u8 bv = (u8)v->args[0]->imm;
      for (u32 k = 0; k < l->size; k++)
        val = (val << 8) | bv;
    } else {
      i64 goff = 0;
      Inst* gb = addrBase(v->args[0], goff);
      const Global& g = M->globals[(u32)gb->imm];
      u64 start = (u64)goff + (u64)(loff - soff);
      for (u32 k = 0; k < l->size; k++)
        val = (val << 8) | g.data[start + (M->bigEndian ? k : l->size - 1 - k)];
    }
    i64 res = canonW(extConst((i64)val, l->size * 8, l->sign), M->wordBits);
    replace(l, constBefore(l, res, IT_W));
    return true;
  }
  if (isFloatTy(l->ty) || isFloatTy(v->ty)) {
    if (l->ty == v->ty) {
      replace(l, v);
      return true;
    }
    if (l->ty == IT_W && l->size * 8u < M->wordBits) {
      u32 at = 0;
      while (at < l->bb->insts.n && l->bb->insts[at] != l)
        at++;
      Inst* bc = insertAt(l->bb, at, Op::Bitcast, IT_W, l->loc, v);
      toExt(l, bc);
      return true;
    }
    dropArgs(l);
    l->op = Op::Bitcast;
    l->imm = 0;
    l->size = 0;
    l->sign = false;
    l->aux = 0;
    l->tc = TC_ANY;
    l->lowBits = 0;
    l->ptr = false;
    addArg(l, v);
    changed = true;
    return true;
  }
  if (l->ty != IT_W || v->ty != IT_W)
    return false;
  if (s->size > l->size) {
    i64 soff = 0, loff = 0;
    addrBase(s->args[0], soff);
    addrBase(l->args[0], loff);
    u32 sh = (u32)(M->bigEndian ? (soff + (i64)s->size) - (loff + (i64)l->size) : loff - soff) * 8u;
    if (sh) {
      u32 at = 0;
      while (at < l->bb->insts.n && l->bb->insts[at] != l)
        at++;
      Inst* r = insertAt(l->bb, at, Op::ShrL, IT_W, l->loc, v);
      addArg(r, constBefore(r, (i64)sh, IT_W));
      v = r;
    }
  }
  if (l->size * 8u >= M->wordBits) {
    replace(l, v);
    return true;
  }
  toExt(l, v);
  return true;
}

// a narrow load becomes the extension of v from the load's width
RIVR_NOINLINE void Opt::toExt(Inst* l, Inst* v) {
  dropArgs(l);
  l->op = l->sign ? Op::SExt : Op::ZExt;
  l->imm = l->size * 8;
  l->size = 0;
  l->sign = false;
  l->aux = 0;
  addArg(l, v);
  changed = true;
}

static inline u64 baseHash(Inst* base) {
  u64 k;
  if (fixedAddr(base)) {
    k = ((u64)base->op << 48) ^ ((u64)base->ty << 40) ^ ((u64)base->aux << 32) ^ (u64)base->imm;
    k ^= 0x9e3779b97f4a7c15ull;
  } else {
    k = (u64)(uintptr_t)base;
  }
  k ^= k >> 30;
  k *= 0xbf58476d1ce4e5b9ull;
  k ^= k >> 27;
  return k;
}

static inline u32 objHash(Op op, i64 imm) {
  u32 k = (u32)imm * 2u + (op == Op::Global ? 1u : 0u);
  return k ^ (k >> 6);
}

void Opt::ensureBlkMem() {
  if (blkMemEpoch == memEpoch && blkMemCfgEpoch == f->cfgEpoch)
    return;
  u32 nb = f->blocks.n;
  blkMem.resize(nb);
  u8 fnFlags = 0;
  for (u32 k = 0; k < nb; k++) {
    Block* b = f->blocks[k];
    b->id = k;
    u8 fl = 0;
    for (Inst* i : b->insts) {
      if (i->dead)
        continue;
      Op op = i->op;
      if (isVolatileMem(i))
        fl |= BM_VOL;
      if (op == Op::Load || op == Op::VLoad) {
        fl |= BM_LOAD;
      } else if (op == Op::Store || op == Op::VStore) {
        fl |= BM_STORE;
        if (!i->vol)
          fl |= BM_NONVOL_STORE;
      } else if (isMemBarrier(op) && !isConstCall(*M, i)) {
        fl |= BM_CALL;
      } else if (op == Op::SlotEnd) {
        fl |= BM_SLOTEND;
      }
    }
    blkMem[k] = BlkMemSum{fl};
    fnFlags |= fl;
  }
  fnMemFlags = fnFlags;
  blkMemEpoch = memEpoch;
  blkMemCfgEpoch = f->cfgEpoch;
}

// the memory accesses, copies, calls and scope ends of block b
RIVR_NOINLINE void Opt::memOpsOf(Block* b, Vec<MemOp>& ops) {
  for (Inst* i : b->insts) {
    if (i->dead)
      continue;
    Op op = i->op;
    if (op == Op::Load || op == Op::VLoad || op == Op::Store || op == Op::VStore || op == Op::SlotEnd || isVolatileMem(i) ||
        (isMemBarrier(op) && !isConstCall(*M, i))) {
      MemOp mo{};
      mo.i = i;
      describe(mo);
      ops.push(mo);
    }
  }
}

static u32 baseAlign(const IRModule& M, const IRFunc* f, const Inst* base) {
  if (base->op == Op::Slot)
    return f->slots[(u32)base->imm].align;
  return base->op == Op::Global ? M.globals[(u32)base->imm].align : 1;
}

RIVR_NOINLINE void Opt::describe(MemOp& mo) {
  Inst* i = mo.i;
  bool block = i->op == Op::MemCopy || i->op == Op::MemSet;
  if (!block && i->op != Op::Load && i->op != Op::VLoad && i->op != Op::Store && i->op != Op::VStore)
    return;
  Inst* a = i->args[0];
  mo.obj = addrObj(a);
  mo.base = addrBase(a, mo.off);
  mo.priv = mo.obj && privateObject(mo.obj);
  if (block) {
    mo.size = isC(i->args[2]) && i->args[2]->imm > 0 && i->args[2]->imm <= 0x7fffffff ? (u32)i->args[2]->imm : 0;
    mo.tc = TC_ANY;
  } else {
    mo.size = irAccessBytes(i);
    mo.tc = i->tc;
    mo.ro = readOnlyObject(*M, mo.obj);
  }
}

// a load a phi may replace: nothing in its block before it could overwrite it
bool Opt::phiLoad(Inst* i) {
  return i->op == Op::Load && !i->vol && (isFloatTy(i->ty) || i->ty == IT_W);
}

// A load of the same address, size and lanes as one available on every
// path to it (no store that may alias, no call in between) is that load,
// and a load of what an available store wrote is the stored value.
// An access available at a block's entry dominates it, so what its
// immediate dominator provides, less what the blocks on the paths between
// the two overwrite, is all of it. One table serves the walk of the
// dominator tree: leaving a block undoes its changes in reverse, which
// links the entries where they were (Knuth, "Dancing Links", 2000).
// pre: what each predecessor of a join provides for the loads there
RIVR_NOINLINE bool Opt::walkLoads(bool apply, bool pre) {
  ensureBlkMem();
  if (!(fnMemFlags & (BM_LOAD | BM_STORE)))
    return false;
  ensureDomKids();
  slotEscapeAnalysis();
  u32 nb = f->blocks.n;
  Vec<MemOp>& ops = scrMemOps;
  Vec<u32>&first = scrU32, &seen = scrU32b;
  ops.clear();
  first.assign(nb + 1, 0);
  seen.assign(nb, 0);
  for (u32 k = 0; k < nb; k++) {
    first[k] = ops.n;
    if (blkMem[k].flags)
      memOpsOf(f->blocks[k], ops);
  }
  first[nb] = ops.n;
  if (pre) {
    preLoads.clear();
    preFirst.assign(nb + 1, 0);
    for (u32 k = 0; k < nb; k++) {
      preFirst[k] = preLoads.n;
      if (f->blocks[k]->preds.n > 1)
        for (u32 q = first[k]; q < first[k + 1]; q++) {
          Inst* i = ops[q].i;
          if (isMemBarrier(i->op) || i->op == Op::SlotEnd || isVolatileMem(i))
            break;
          if (phiLoad(i))
            for (u32 n = 0; n < f->blocks[k]->preds.n; n++)
              preLoads.push(PreLoad{i, q, nullptr});
        }
    }
    preFirst[nb] = preLoads.n;
  }

  // mixed: a store of another type class may have written its memory since,
  // so only loads of its class see its value.
  // class lists: 0: unknown object, 1: escaping object, 2: private global,
  // 3: private slot, 4: read only
  struct AvailEnt {
    Inst* inst;
    Inst* val;
    u32 oi, bh, oh;
    i32 basePrev, baseNext, objPrev, objNext, clsPrev, clsNext;
    u8 cls;
    bool mixed;
  };
  constexpr u32 CLASSES = 5, AVAIL_WINDOW = 1024;
  u32 bkt = 16;
  while (bkt < ops.n)
    bkt <<= 1;
  u32 mask = bkt - 1;
  enum : u8 { INSERT,
              REMOVE,
              MIX };
  struct Undo {
    i32 s;
    u8 what;
  };
  struct WalkLoadsScratch {
    Vec<AvailEnt> ents;
    Vec<i32> baseHead, objHead;
    Vec<Undo> undo;
    Vec<u32> marks;
  };
  static thread_local WalkLoadsScratch wls;
  Vec<AvailEnt>& ents = wls.ents;
  Vec<i32>&baseHead = wls.baseHead, &objHead = wls.objHead;
  ents.clear();
  baseHead.assign(bkt, -1);
  objHead.assign(bkt, -1);
  i32 clsHead[CLASSES] = {-1, -1, -1, -1, -1};
  u32 live = 0;
  Block* at = nullptr;  // where the aliasing holds
  Vec<Undo>& undo = wls.undo;
  undo.clear();

  auto linkHead = [](i32& head, i32 s, auto prev, auto next) {
    i32 h = head;
    prev(s) = -1;
    next(s) = h;
    if (h >= 0)
      prev(h) = s;
    head = s;
  };
  auto unlinkList = [](i32& head, i32 s, auto prev, auto next) {
    i32 p = prev(s), n = next(s);
    (p >= 0 ? next(p) : head) = n;
    if (n >= 0)
      prev(n) = p;
  };
  auto relinkList = [](i32& head, i32 s, auto prev, auto next) {
    i32 p = prev(s), n = next(s);
    (p >= 0 ? next(p) : head) = s;
    if (n >= 0)
      prev(n) = s;
  };
  auto baseP = [&](i32 s) -> i32& { return ents[(u32)s].basePrev; };
  auto baseN = [&](i32 s) -> i32& { return ents[(u32)s].baseNext; };
  auto objP = [&](i32 s) -> i32& { return ents[(u32)s].objPrev; };
  auto objN = [&](i32 s) -> i32& { return ents[(u32)s].objNext; };
  auto clsP = [&](i32 s) -> i32& { return ents[(u32)s].clsPrev; };
  auto clsN = [&](i32 s) -> i32& { return ents[(u32)s].clsNext; };
  auto lists = [&](i32 s, auto change) {
    AvailEnt& e = ents[(u32)s];
    change(baseHead[e.bh], s, baseP, baseN);
    if (e.oh != ~0u)
      change(objHead[e.oh], s, objP, objN);
    change(clsHead[e.cls], s, clsP, clsN);
  };
  auto remove = [&](i32 s) {
    lists(s, unlinkList);
    live--;
    undo.pushFast(Undo{s, REMOVE});
  };
  // each entry of a list that test accepts goes
  auto removeIf = [&](i32 s, auto next, auto test) {
    while (s >= 0) {
      i32 n = next(s);
      if (test(ents[(u32)s], ops[ents[(u32)s].oi]))
        remove(s);
      s = n;
    }
  };
  auto insert = [&](u32 oi, Inst* val = nullptr) {
    if (ops[oi].obj == &anyObj)
      return;
    // searches stay short: of too many accesses the older half is forgotten
    if (live >= AVAIL_WINDOW)
      for (i32 h : clsHead)
        removeIf(h, clsN, [&](AvailEnt& e, const MemOp&) { return (u32)(&e - ents.p) + AVAIL_WINDOW / 2 < ents.n; });
    const MemOp& xm = ops[oi];
    AvailEnt e{};
    e.inst = xm.i;
    e.val = val ? val : xm.i;
    e.oi = oi;
    e.bh = baseHash(xm.base) & mask;
    e.oh = xm.obj && !xm.ro ? objHash(xm.obj->op, xm.obj->imm) & mask : ~0u;
    e.cls = xm.ro ? 4 : !xm.obj                                                                                    ? 0
                    : xm.obj->op == Op::Slot && (u32)xm.obj->imm < slotEscapes.n && !slotEscapes[(u32)xm.obj->imm] ? 3
                    : xm.priv                                                                                      ? 2
                                                                                                                   : 1;
    i32 s = (i32)ents.n;
    ents.pushFast(e);
    lists(s, linkHead);
    live++;
    undo.pushFast(Undo{s, INSERT});
  };
  auto undoTo = [&](u32 n) {
    while (undo.n > n) {
      Undo u = undo.back();
      undo.pop();
      if (u.what == MIX) {
        ents[(u32)u.s].mixed = false;
      } else if (u.what == REMOVE) {
        lists(u.s, relinkList);
        live++;
      } else {
        lists(u.s, unlinkList);
        ents.pop();
        live--;
      }
    }
  };
  auto privateAt = [&](Inst* o, bool priv) { return priv || (o->op == Op::Slot && slotPrivateAt((u32)o->imm, at)); };

  auto isRedundantStore = [this](Inst* x, Inst* xv, Inst* i) RIVR_NOINLINE -> bool {
    return x->size == i->size && covers(x, i) && sameAddr(x->args[0], i->args[0]) &&
           ((x->op == Op::Store &&
             (x->args[1] == i->args[1] ||
              (isC(x->args[1]) && isC(i->args[1]) && x->args[1]->ty == i->args[1]->ty &&
               x->args[1]->imm == i->args[1]->imm))) ||
            (x->op == Op::Load && xv == i->args[1]));
  };

  auto matchAvailLoad = [this](Inst* i, Inst* a, const MemOp* im, const MemOp* am, Inst*& st, Inst*& same,
                               Inst*& wid) RIVR_NOINLINE -> bool {
    if (a->op == Op::Store || a->op == Op::VStore) {
      if (forwards(i, a)) {
        st = a;
        return true;
      }
      return false;
    }
    if (a->op == i->op && a->ty == i->ty && a->size == i->size && a->sign == i->sign && a->aux == i->aux && a->imm == i->imm &&
        sameAddr(a->args[0], i->args[0]) &&
        (i->op == Op::Load || (sameVl(a->args[1], i->args[1]) && (a->bb == i->bb || (M->vec.bytes && isC(a->args[1])))))) {
      same = a;
      return true;
    }
    // a part of a wider load; one that takes two shifts is loaded again
    if (!wid && i->op == Op::Load && a->op == Op::Load && i->ty == IT_W && a->ty == IT_W &&
        !a->aux && !i->aux && !a->imm && !i->imm && a->size >= i->size && i->size && sameAddr(am->base, im->base) &&
        am->off <= im->off) {
      i64 iend = 0, aend = 0;
      if (!__builtin_add_overflow(im->off, (i64)i->size, &iend) && !__builtin_add_overflow(am->off, (i64)a->size, &aend) &&
          iend <= aend && ((M->features & FT_FIELD) || (M->bigEndian ? iend == aend : am->off == im->off)))
        wid = a;
    }
    return false;
  };

  auto storeMayAlias = [&](Inst* sa, u32 isz, u8 itc, Inst* xa, u32 xsz, u8 xtc) RIVR_NOINLINE -> bool {
    if (!classesAlias(*M, itc, xtc)) {
      ScaledAddr d1 = decomposeScaledAddr(sa, true), d2 = decomposeScaledAddr(xa, true);
      bool idxSame = d1.idx && d1.idx == d2.idx && d1.sh == d2.sh && sameObject(d1.base, d2.base);
      return idxSame && constOffsetsOverlap(*M, d1.off, isz, d2.off, xsz);
    }
    return mayAlias(sa, isz, xa, xsz, at, itc, xtc);
  };

  auto roVStore = [&](Inst* s, u32 sz, const Global*& g, u64& goff) -> bool {
    if (s->op != Op::VStore || !sz)
      return false;
    u32 vn = wholeVec(s);
    Inst* v = s->args[1];
    if (!vn || v->op != Op::VLoad || wholeVec(v) != vn || s->size != laneBytes(v->ty) || v->size != s->size ||
        vn * s->size != sz)
      return false;
    i64 o = 0;
    Inst* gb = addrBase(v->args[0], o);
    if (gb->op != Op::Global || (u32)gb->imm >= M->globals.n || o < 0)
      return false;
    const Global& gl = M->globals[(u32)gb->imm];
    if (gl.sect != Global::RODATA || gl.undef || gl.refs.n || (u64)o + sz > gl.data.n)
      return false;
    g = &gl;
    goff = (u64)o;
    return true;
  };
  auto mayAliasStore = [&](Inst* sa, const MemOp& im, Inst* x, const MemOp& xm) -> bool {
    if (sameObject(im.base, xm.base)) {
      if (!constOffsetsOverlap(*M, im.off, im.size, xm.off, xm.size))
        return false;
      const Global *gi = nullptr, *gx = nullptr;
      u64 oi = 0, ox = 0;
      i64 iend = 0, xend = 0;
      if (sameAddr(im.base, xm.base) && roVStore(im.i, im.size, gi, oi) && roVStore(x, xm.size, gx, ox) &&
          !__builtin_add_overflow(im.off, (i64)im.size, &iend) && !__builtin_add_overflow(xm.off, (i64)xm.size, &xend)) {
        i64 lo = im.off > xm.off ? im.off : xm.off;
        i64 hi = iend < xend ? iend : xend;
        bool same = lo < hi;
        for (i64 p = lo; same && p < hi; p++)
          same = gi->data[oi + (u64)(p - im.off)] == gx->data[ox + (u64)(p - xm.off)];
        if (same)
          return false;
      }
      return true;
    }
    return storeMayAlias(sa, im.size, im.tc, x->args[0], xm.size, xm.tc);
  };

  auto all = [](AvailEnt&, const MemOp&) { return true; };
  // a landing pad is entered from inside blocks: nothing is known there
  auto pad = [&] {
    for (i32 h : clsHead)
      removeIf(h, clsN, all);
  };
  auto reachable = [&](AvailEnt& e, const MemOp& xm) { return e.cls != 1 || !privateAt(xm.obj, xm.priv); };

  auto killByStore = [&](Inst* i, const MemOp& im) {
    Inst *sa = i->args[0], *os = im.obj;
    // gone, or mixed if only the classes tell them apart
    auto hit = [&](AvailEnt& e, const MemOp& xm) {
      if (mayAliasStore(sa, im, e.inst, xm))
        return true;
      if (!e.mixed && !classesAlias(*M, im.tc, xm.tc) && !sameObject(im.base, xm.base)) {
        e.mixed = true;
        undo.push(Undo{(i32)(&e - ents.p), MIX});
      }
      return false;
    };
    if (os)
      removeIf(objHead[objHash(os->op, os->imm) & mask], objN,
               [&](AvailEnt& e, const MemOp& xm) { return xm.obj->op == os->op && xm.obj->imm == os->imm && hit(e, xm); });
    if (os == &anyObj)
      for (u32 c = 1; c < 4; c++)
        removeIf(clsHead[c], clsN, hit);
    if (!os || !privateAt(os, im.priv))
      removeIf(clsHead[0], clsN, hit);
    if (!os)
      removeIf(clsHead[1], clsN, [&](AvailEnt& e, const MemOp& xm) { return reachable(e, xm) && hit(e, xm); });
  };

  // what op i overwrites
  auto clobber = [&](const MemOp& im) {
    Inst* i = im.i;
    if (!live || i->dead || im.noop)
      return;
    // a slot's bytes are dead from its scope's end: what was read or written
    // before says nothing of a later access (the slot may share memory then)
    if (i->op == Op::SlotEnd) {
      removeIf(objHead[objHash(Op::Slot, i->imm) & mask], objN,
               [&](AvailEnt&, const MemOp& xm) { return xm.obj->op == Op::Slot && xm.obj->imm == i->imm; });
      return;
    }
    if ((i->op == Op::MemCopy || i->op == Op::MemSet) && !i->vol) {
      if (!isC(i->args[2]) || i->args[2]->imm != 0)
        killByStore(i, im);
      return;
    }
    // calls write globals by name, but no slot whose address stays here;
    // volatile accesses order those of memory other hands may reach
    if (isMemBarrier(i->op) || isVolatileMem(i)) {
      bool pureCall = isPureCall(*M, i);
      if (!M->vec.bytes && (isCall(i->op) || i->op == Op::Syscall || i->op == Op::Asm))
        for (i32 h : clsHead)
          removeIf(h, clsN, [](AvailEnt& e, const MemOp&) { return e.inst->op == Op::VLoad || e.inst->op == Op::VStore; });
      if (pureCall)
        return;
      removeIf(clsHead[0], clsN, all);
      removeIf(clsHead[1], clsN, reachable);
      if (isMemBarrier(i->op)) {
        removeIf(clsHead[2], clsN, all);
        return;
      }
      if (i->op == Op::Store || i->op == Op::VStore) {
        auto hit = [&](AvailEnt& e, const MemOp& xm) { return mayAlias(i->args[0], im.size, e.inst->args[0], xm.size, at); };
        for (u32 c = 1; c < 4; c++)
          removeIf(clsHead[c], clsN, hit);
      }
      return;
    }
    if (i->op == Op::Store || i->op == Op::VStore)
      killByStore(i, im);
  };

  // a load whose bytes narrower available stores wrote together: their values
  // joined, instead of a store forwarding no CPU does (of few not constant)
  auto joinStores = [&](Inst* i, const MemOp& im, i32 s) RIVR_NOINLINE -> bool {
    constexpr u32 JOINED = 4;
    if (i->op != Op::Load || i->ty != IT_W || i->size < 2 || M->level < 2)
      return false;
    Vec<Inst*>& part = scrInsts3;
    Vec<i64> partAt;
    part.clear();
    partAt.clear();
    u32 need = (1u << i->size) - 1, vars = 0;
    for (; s >= 0 && need; s = ents[(u32)s].baseNext) {
      Inst* x = ents[(u32)s].inst;
      const MemOp& xm = ops[ents[(u32)s].oi];
      u64 at = (u64)xm.off - (u64)im.off;
      if (x->dead || x->op != Op::Store || x->args[1]->ty != IT_W || x->size >= i->size || at > (u64)(i->size - x->size) || !sameAddr(xm.base, im.base))
        continue;
      u32 m = ((1u << x->size) - 1) << at;
      if ((need & m) != m)
        return false;
      need &= ~m;
      vars += !isC(x->args[1]);
      part.push(x);
      partAt.push(xm.off);
    }
    if (need || vars > (M->size ? JOINED / 2 : JOINED))
      return false;
    if (!apply)
      return true;
    u32 j = indexOf(i->bb, i);
    Inst* v = nullptr;
    u64 cst = 0;
    for (u32 k = 0; k < part.n; k++) {
      Inst* x = part[k];
      u32 bits = x->size * 8;
      u64 at = ((u64)partAt[k] - (u64)im.off) * 8, sh = M->bigEndian ? i->size * 8 - bits - at : at;
      if (isC(x->args[1])) {
        cst |= ((u64)x->args[1]->imm & lowMask(bits)) << sh;
        continue;
      }
      Inst* p = insertAt(i->bb, j++, Op::ZExt, IT_W, i->loc, x->args[1]);
      p->imm = bits;
      if (sh) {
        Inst* c = f->newConst((i64)sh, IT_W, i->bb, i->loc);
        i->bb->insts.insert(j++, c);
        p = insertAt(i->bb, j++, Op::Shl, IT_W, i->loc, p, c);
      }
      v = v ? insertAt(i->bb, j++, Op::Or, IT_W, i->loc, v, p) : p;
    }
    if (cst || !v) {
      Inst* c = f->newConst(canonW((i64)cst, M->wordBits), IT_W, i->bb, i->loc);
      i->bb->insts.insert(j++, c);
      v = v ? insertAt(i->bb, j++, Op::Or, IT_W, i->loc, v, c) : c;
    }
    if (i->size * 8u >= M->wordBits)
      replace(i, v);
    else
      toExt(i, v);
    return true;
  };

  // the entries at the address of im and around it, the latest first
  auto find = [&](const MemOp& im, auto take) {
    bool fixed = fixedAddr(im.base);
    for (i32 s = baseHead[baseHash(im.base) & mask]; s >= 0; s = ents[(u32)s].baseNext) {
      AvailEnt& e = ents[(u32)s];
      const MemOp& xm = ops[e.oi];
      if (!e.inst->dead && !e.val->dead && (xm.base == im.base || (fixed && xm.base->op == im.base->op && xm.base->imm == im.base->imm)) && take(e, xm))
        return e.val;
    }
    return (Inst*)nullptr;
  };

  // A load from a copy (a store of an unchanged load) whose source nothing has
  // overwritten since reads the source instead: the copy may be dead then.
  // size bytes at offset at of a load may stand at any address (unless in an object aligned for them)
  auto anyAlign = [&](const MemOp& l, i64 at, u32 size) {
    bool unaligned = l.i->op == Op::VLoad ? l.i->aux != 2 : (l.i->aux == 1 || l.i->size < size || (u64)at % size != 0);
    return unaligned && (baseAlign(*M, f, l.base) < size || ((u64)l.off + (u64)at) % size != 0);
  };
  auto readSource = [&](MemOp& im) RIVR_NOINLINE -> bool {
    Inst *i = im.i, *src = nullptr;
    i64 at = 0;
    bool any = false;
    if (!im.size)
      return false;
    find(im, [&](AvailEnt& e, const MemOp& am) {
      Inst* x = e.inst;
      if (e.mixed || (x->op != Op::Store && x->op != Op::VStore) || (u64)im.off - (u64)am.off > am.size ||
          (u64)im.off - (u64)am.off + im.size > am.size)
        return false;
      Inst* l = copySource(x);
      at = im.off - am.off;
      if (!l || (!(M->features & FT_MISALIGNED) && (i->size > l->size || at % i->size)) ||
          (i->op == Op::VLoad && M->vec.align && !M->vec.alignOpt))
        return false;
      MemOp lm{};
      lm.i = l;
      describe(lm);
      any = anyAlign(lm, at, i->size);
      if (any && ((!(M->features & FT_MISALIGNED) && !i->aux) || (M->fpAligned && isFloatTy(i->ty))))
        return false;
      if (find(lm, [&](AvailEnt& s, const MemOp&) { return s.inst == l && !s.mixed; }))
        src = l;
      return true;
    });
    if (!src)
      return false;
    Inst* a = src->args[0];
    if (at) {
      a = insertAt(i->bb, indexOf(i->bb, i), Op::Add, IT_W, i->loc, a);
      addArg(a, constBefore(a, at, IT_W));
    }
    setArg(i, 0, a);
    if (i->op == Op::VLoad || any)
      i->aux = i->op != Op::VLoad;
    i->tc = TC_ANY;
    changed = true;
    describe(im);
    return true;
  };

  // a lane of a vector stored to a slot is read from its register
  auto readLane = [&](const MemOp& im) RIVR_NOINLINE -> bool {
    Inst *i = im.i, *st = nullptr;
    i64 at = 0;
    bool fl = i->ty == IT_F32 || i->ty == IT_F64;
    if (i->op != Op::Load || i->aux || i->imm || (!fl && i->ty != IT_W) || im.size < 2 ||
        (im.size == 2 && !M->vec.ownLanes && !(M->vec.caps[IT_V16 - IT_V8] & VC_EXTRACT)) || im.size * 8 > (fl ? 64 : M->wordBits) ||
        !im.obj || im.obj->op != Op::Slot)
      return false;
    find(im, [&](AvailEnt& e, const MemOp& am) {
      Inst* x = e.inst;
      at = im.off - am.off;
      if (e.mixed || x->op != Op::VStore || !wholeVec(x) || x->size != laneBytes(x->args[1]->ty) || at < 0 || at % im.size ||
          at + im.size > std::min(am.size, (u32)M->vec.lanes))
        return false;
      st = x;
      return true;
    });
    if (!st)
      return false;
    // under a vector length where the vector was stored, else at the load
    Inst* v = st->args[1];
    Block* b = M->vec.bytes ? i->bb : st->bb;
    u32 pos = M->vec.bytes ? indexOf(b, i) : indexOf(b, st) + 1, own = laneBytes(v->ty);
    auto lane = [&](u32 size, u32 k) {
      Inst* e = insertAt(b, pos++, Op::VExtract, i->ty, i->loc, v);
      if (!M->vec.bytes)
        addArg(e, st->args[2]);
      e->size = (u8)size;
      e->imm = k;
      return e;
    };
    if (M->vec.ownLanes && (im.size != own || isVecFloat(v->ty) != fl)) {
      // two lanes loaded as one word, if its users take them apart
      if (fl || isVecFloat(v->ty) || im.size != 2 * own || M->bigEndian || im.size * 8 != M->wordBits)
        return false;
      auto high = [&](Inst* u, u32 k) { return u->op == Op::ShrL && !k && isC(u->args[1]) && u->args[1]->imm >= 8 * own && u->args[1]->imm < M->wordBits; };
      for (Inst* u : i->users)
        for (u32 k = 0; k < u->args.n && u->op != Op::DbgValue; k++)
          if (u->args[k] == i && !high(u, k) && needs(u, k, demand(u)) > 8 * own)
            return false;
      Inst *lo = lane(own, (u32)(at / own)), *hi = lane(own, (u32)(at / own) + 1);
      for (u32 n = i->users.n; n-- > 0;) {
        if (n >= i->users.n)
          continue;
        Inst* u = i->users[n];
        if (u->op == Op::DbgValue) {
          dropArgs(u);
        } else if (high(u, 0)) {
          Inst* c = insertAt(u->bb, indexOf(u->bb, u), Op::Const, IT_W, u->loc);
          c->imm = u->args[1]->imm - 8 * own;
          setArg(u, 0, hi);
          setArg(u, 1, c);
        } else {
          for (u32 k = 0; k < u->args.n; k++)
            if (u->args[k] == i)
              setArg(u, k, lo);
        }
      }
      return changed = true;
    }
    Inst* e = lane(im.size, (u32)(at / im.size));
    if (fl || im.size * 8 == M->wordBits)
      replace(i, e);
    else
      toExt(i, e);
    return changed = true;
  };

  auto load = [&](MemOp& im) {
    Inst *i = im.i, *same = nullptr, *st = nullptr, *wid = nullptr;
    find(im, [&](AvailEnt& e, const MemOp& am) {
      if (am.off != im.off) {
        i64 iend = 0, aend = 0;
        if (e.val != e.inst || e.inst->size <= i->size || !i->size || am.off > im.off ||
            __builtin_add_overflow(im.off, (i64)i->size, &iend) ||
            __builtin_add_overflow(am.off, (i64)e.inst->size, &aend) || iend > aend)
          return false;
      }
      if (e.mixed && !covers(e.inst, i))
        return false;
      if (!matchAvailLoad(i, e.inst, &im, &am, st, same, wid))
        return false;
      if (e.val != e.inst) {
        if (same) {
          same = e.val;
          return true;
        }
        wid = nullptr;
        return false;
      }
      return true;
    });
    if (!st && !same && !wid && i->op == Op::VLoad)
      return apply && find(im, [&](AvailEnt& e, const MemOp& am) { return !e.mixed && am.off == im.off && forwardCopies(i, e.inst); });
    if (!st && !same && !wid)
      return joinStores(i, im, baseHead[baseHash(im.base) & mask]);
    if (!apply)
      return true;
    if (st) {
      forwardStore(i, st);
    } else if (same) {
      replace(i, same);
    } else {
      Inst* v = wid;
      if (wid->size > i->size) {
        i64 aoff = 0, ioff = 0;
        addrBase(wid->args[0], aoff);
        addrBase(i->args[0], ioff);
        u32 sh = (u32)(M->bigEndian ? (aoff + (i64)wid->size) - (ioff + (i64)i->size) : ioff - aoff) * 8u;
        if (sh) {
          Inst* r = insertAt(i->bb, indexOf(i->bb, i), Op::ShrL, IT_W, i->loc, v);
          addArg(r, constBefore(r, (i64)sh, IT_W));
          v = r;
        }
      }
      if (i->size * 8u >= M->wordBits)
        replace(i, v);
      else
        toExt(i, v);
    }
    return true;
  };

  Vec<u8> isTrapTgt;
  if (f->hasTraps) {
    isTrapTgt.assign(f->blocks.n, 0);
    for (Block* tb : f->blocks)
      for (Inst* ti : tb->insts)
        if (!ti->dead && (ti->op == Op::LoadTrap || ti->op == Op::StoreTrap) && ti->tgt[0])
          isTrapTgt[ti->tgt[0]->id] = 1;
  }
  auto isPadBlk = [&](const Block* bk) -> bool { return bk->isEhPad || (isTrapTgt.n && isTrapTgt[bk->id]); };

  auto visit = [&](Block* b) {
    // what the blocks between the dominator and b overwrite
    if (isPadBlk(b))
      pad();
    if (b->id && live) {
      Vec<Block*>& work = scrBlocks;
      work.clear();
      auto from = [&](Block* x) {
        for (Block* p : x->preds)
          if ((i32)p->id != idom[b->id] && seen[p->id] != b->id && (!p->id || idom[p->id] >= 0)) {
            seen[p->id] = b->id;
            work.push(p);
          }
      };
      from(b);
      for (u32 k = 0; k < work.n && live; k++) {
        at = work[k];
        if (isPadBlk(at))
          pad();
        if (blkMem[at->id].flags & (BM_STORE | BM_CALL | BM_VOL | BM_SLOTEND))
          for (u32 q = first[at->id]; q < first[at->id + 1]; q++)
            clobber(ops[q]);
        from(at);
      }
    }
    at = b;
    // Existing-phi load availability: if every predecessor of join block b
    // leaves a dominating address holding the corresponding incoming value of
    // an existing Phi p, then memory at that address holds p on entry to b.
    if (apply && !isPadBlk(b) && b->preds.n >= 2 && b->preds.n <= 8 && b->insts.n && b->insts[0]->op == Op::Phi) {
      auto clobbersPhiLoad = [&](const MemOp& xm, Inst* l0, const MemOp& lm, Block* cur) -> bool {
        Inst* mi = xm.i;
        if (mi->dead || xm.noop)
          return false;
        Op op = mi->op;
        if (op == Op::SlotEnd)
          return lm.obj && lm.obj->op == Op::Slot && mi->imm == lm.obj->imm;
        if (op == Op::MemCopy || op == Op::MemSet)
          return !isC(mi->args[2]) || mi->args[2]->imm != 0;
        if (isMemBarrier(op) || isVolatileMem(mi)) {
          if (isPureCall(*M, mi))
            return false;
          if (lm.ro)
            return false;
          if (lm.obj && (lm.priv || (lm.obj->op == Op::Slot && slotPrivateAt((u32)lm.obj->imm, cur))))
            return isMemBarrier(op) ? !lm.obj || lm.obj->op != Op::Slot : mayAlias(mi->args[0], xm.size, l0->args[0], lm.size, cur);
          return true;
        }
        if (op == Op::Store || op == Op::VStore) {
          if (sameObject(xm.base, lm.base))
            return constOffsetsOverlap(*M, xm.off, xm.size, lm.off, lm.size);
          return mayAlias(mi->args[0], xm.size, l0->args[0], lm.size, cur, TC_ANY, TC_ANY);
        }
        return false;
      };
      for (Inst* p : b->insts) {
        if (p->dead)
          continue;
        if (p->op != Op::Phi)
          break;
        if ((p->ty != IT_W && !isFloatTy(p->ty)) || p->args.n != b->preds.n)
          continue;
        Inst* l0 = nullptr;
        for (Inst* a : p->args)
          if (!a->dead && a != p && phiLoad(a) && a->ty == p->ty && a->size && !a->aux && !a->imm) {
            Inst* ad = a->args[0];
            if (isC(ad) || ad->op == Op::Global || (ad->bb != b && order[ad->bb->id] >= 0 && dominates(ad->bb, b))) {
              l0 = a;
              break;
            }
          }
        if (!l0)
          continue;
        u32 l0Oi = ~0u;
        for (u32 q = first[l0->bb->id]; q < first[l0->bb->id + 1]; q++)
          if (ops[q].i == l0) {
            l0Oi = q;
            break;
          }
        if (l0Oi == ~0u || ops[l0Oi].obj == &anyObj)
          continue;
        const MemOp& lm = ops[l0Oi];
        Inst* ad = l0->args[0];
        bool ok = true;
        for (u32 k = 0; k < b->preds.n && ok; k++) {
          Block* pr = b->preds[k];
          Inst* v = p->args[k];
          if (order[pr->id] < 0 || v->dead || v == p) {
            ok = false;
            break;
          }
          bool matchLoad = v->op == Op::Load && !v->vol && v->ty == l0->ty && v->size == l0->size && v->sign == l0->sign &&
                           v->aux == l0->aux && v->imm == l0->imm && v->tc == l0->tc && sameAddr(v->args[0], ad);
          bool edgeOk = false;
          Block* cur = pr;
          for (u32 hop = 0; hop < 4 && cur; hop++) {
            if (isPadBlk(cur))
              break;
            bool found = false, clob = false;
            u32 q0 = first[cur->id], q1 = first[cur->id + 1];
            if (q1 - q0 > 32)
              break;
            for (u32 q = q1; q-- > q0;) {
              const MemOp& xm = ops[q];
              Inst* mi = xm.i;
              if (mi->dead || xm.noop)
                continue;
              if (matchLoad && mi == v) {
                found = true;
                break;
              }
              if (mi->op == Op::Store && !mi->vol && mi->size == l0->size && mi->args[1] == v && mi->args[1]->ty == l0->ty &&
                  (l0->ty != IT_W || l0->size * 8u >= M->wordBits) && (l0->tc == TC_ANY || mi->tc == l0->tc) &&
                  sameAddr(mi->args[0], ad)) {
                found = true;
                break;
              }
              if (clobbersPhiLoad(xm, l0, lm, cur)) {
                clob = true;
                break;
              }
            }
            if (found) {
              edgeOk = true;
              break;
            }
            if (clob)
              break;
            if (cur->preds.n == 1 && cur->preds[0] != b && order[cur->preds[0]->id] >= 0)
              cur = cur->preds[0];
            else
              break;
          }
          if (!edgeOk)
            ok = false;
        }
        if (ok)
          insert(l0Oi, p);
      }
    }
    for (u32 q = first[b->id]; q < first[b->id + 1]; q++) {
      MemOp& im = ops[q];
      Inst* i = im.i;
      if (i->dead)
        continue;
      if (apply && changed)
        describe(im);
      if ((i->op == Op::Load || i->op == Op::VLoad) && !i->vol) {
        bool done = load(im);
        if (!done && apply)
          while (!done && readSource(im))
            done = load(im);
        if (!done && laneReads && apply)
          done = readLane(im);
        if (!done)
          insert(q);
        continue;
      }
      // a store of the exact value already held at the address is a no-op
      if (i->op == Op::Store && !i->vol &&
          find(im, [&](AvailEnt& e, const MemOp& xm) { return !e.mixed && xm.off == im.off && isRedundantStore(e.inst, e.val, i); })) {
        im.noop = true;
        if (apply)
          kill(i);
        continue;
      }
      clobber(im);
      if (!i->vol && (i->op == Op::Store || (i->op == Op::VStore && i->args.n == 3 && !i->imm && (i->aux == 0 || i->aux == 2))))
        insert(q);
    }
    if (!pre || !live)
      return;
    for (Block* s : b->succs) {
      u32 np = s->preds.n;
      for (u32 k = 0; k < np && preFirst[s->id] < preFirst[s->id + 1]; k++)
        if (s->preds[k] == b)
          for (u32 q = preFirst[s->id] + k; q < preFirst[s->id + 1]; q += np) {
            Inst* i = preLoads[q].i;
            MemOp key = ops[preLoads[q].op];
            Inst* kb = key.base;
            i64 koff = key.off;
            if (kb->op == Op::Add && kb->ty == IT_W && isC(kb->args[0]) && kb->args[1]->op == Op::Phi && kb->args[1]->bb == s &&
                !__builtin_add_overflow(koff, kb->args[0]->imm, &koff))
              kb = kb->args[1];
            bool phiAd = false;
            if (kb->op == Op::Phi && kb->bb == s && k < kb->args.n) {
              i64 eOff = 0;
              Inst* eb = addrBase(kb->args[k], eOff);
              if (__builtin_add_overflow(eOff, koff, &eOff))
                continue;
              key.base = eb;
              key.off = eOff;
              phiAd = true;
            }
            preLoads[q].from = find(key, [&](AvailEnt& e, const MemOp& am) {
              Inst* a = e.inst;
              if (!covers(a, i) || am.off != key.off)
                return false;
              if (a->op == Op::Store)
                return a->size == i->size && a->args[1]->ty == i->ty && (phiAd ? sameAddr(am.base, key.base) : forwards(i, a));
              return a->op == Op::Load && a->ty == i->ty && a->size == i->size && a->sign == i->sign &&
                     a->aux == i->aux && a->imm == i->imm && (phiAd ? sameAddr(am.base, key.base) : sameAddr(a->args[0], i->args[0]));
            });
          }
    }
  };

  Vec<u32>& marks = wls.marks;
  marks.clear();
  bool had = changed;
  changed = false;
  domWalk(
      [&](Block* b) {
        marks.pushFast(undo.n);
        visit(b);
      },
      [&] {
        undoTo(marks.back());
        marks.pop();
      });
  if (bkt > 4096 || ents.cap > 4096 || undo.cap > 8192) {
    trimVec(wls.ents, 65536);
    trimVec(wls.baseHead, 32768);
    trimVec(wls.objHead, 32768);
    trimVec(wls.undo, 65536);
    trimVec(wls.marks, 16384);
  }
  changed |= had;
  return true;
}

bool Opt::loads(bool pre) {
  if (loadsEpoch == memEpoch && loadsCfgEpoch == f->cfgEpoch && (!pre || !loadsAny || preValid))
    return loadsAny;
  u64 m0 = memEpoch, c0 = f->cfgEpoch;
  loadsAny = walkLoads(true, pre);
  bool same = memEpoch == m0 && f->cfgEpoch == c0;
  preValid = pre && loadsAny && same;
  if (same) {
    loadsEpoch = m0;
    loadsCfgEpoch = c0;
  }
  return loadsAny;
}

// Load PRE (Kennedy et al., "Partial redundancy elimination in SSA form",
// TOPLAS 21(3), 1999): a load at a join that
// nothing before it in its block may overwrite takes a phi of what each
// predecessor provides at its end, a store's value or an equal load;
// one predecessor that provides none and leads only here loads it there.
bool Opt::loadPRE() {
  ensureBlkMem();
  if (!(fnMemFlags & BM_LOAD) || (!preValid && !walkLoads(false, true)))
    return false;
  preValid = false;
  bool any = false, split = false;
  u32 known = f->nextId;
  auto dom = [&](Block* a, Block* c) {
    if (c->id >= domIn.n)
      c = c->preds[0];
    return a->id < domIn.n && dominates(a, c);
  };
  Vec<Inst*>& vals = scrInsts;
  Vec<Inst*> stores;
  u32 lim[2] = {M->addr.intRegs >= 24 ? 16u : M->addr.intRegs >= 12 ? 8u
                                                                    : 3u,
                M->addr.fpRegs >= 24 ? 12u : M->addr.fpRegs >= 12 ? 6u
                                                                  : 2u};
  for (Block* b : rpo) {
    if (b->preds.n < 2 || !(blkMem[b->id].flags & BM_LOAD))
      continue;
    bool header = false;
    for (Block* p : b->preds)
      if (p->id < domIn.n && dominates(b, p)) {
        header = true;
        break;
      }
    stores.clear();
    u32 hoisted[2] = {0, 0}, at = preFirst[b->id], end = preFirst[b->id + 1];
    for (u32 k = 0; k < b->insts.n; k++) {
      Inst* i = b->insts[k];
      if (i->dead)
        continue;
      if ((isMemBarrier(i->op) && !(isConstCall(*M, i) && (!f->hasEh || i->vol))) || i->op == Op::SlotEnd || isVolatileMem(i) ||
          i->op == Op::LoadTrap || i->op == Op::StoreTrap ||
          i->op == Op::DivS || i->op == Op::DivU || i->op == Op::RemS || i->op == Op::RemU)
        break;
      if (i->op == Op::Store || i->op == Op::VStore) {
        stores.push(i);
        continue;
      }
      if (!phiLoad(i))
        continue;
      while (at < end && preLoads[at].i != i)
        at += b->preds.n;
      if (at >= end)
        break;
      // one address on every edge: from a block strictly dominating b (or a constant/global),
      // base + constant with base strictly dominating b, or a phi of b (+ optional constant)
      Inst *ad = i->args[0], *base = ad, *offC = nullptr;
      bool phiAd = false;
      bool pureAd = isC(ad) || ad->op == Op::Global;
      if (!pureAd && (ad->bb == b || !dominates(ad->bb, b))) {
        if (ad->op == Op::Phi && ad->bb == b) {
          phiAd = true;
        } else if (ad->op == Op::Add && ad->ty == IT_W) {
          Inst *x = ad->args[0], *y = ad->args[1];
          if (isC(x) && !isC(y))
            std::swap(x, y);
          if (isC(y) && (isC(x) || x->op == Op::Global || (x->bb != b && dominates(x->bb, b)) ||
                         (x->op == Op::Phi && x->bb == b))) {
            base = x;
            offC = y;
            phiAd = base->op == Op::Phi && base->bb == b;
            pureAd = isC(base) || base->op == Op::Global;
          } else {
            continue;
          }
        } else {
          continue;
        }
      }
      // of a load this pass made a phi, preLoads has what the last iteration read
      if (phiAd && base->id >= known)
        continue;
      bool aliased = false;
      for (Inst* s : stores)
        if (mayAlias(s->args[0], irAccessBytes(s), ad, i->size, b, s->tc, i->tc)) {
          aliased = true;
          break;
        }
      if (aliased)
        continue;
      bool narrow = i->ty == IT_W && i->size * 8u < M->wordBits;
      u32 cls = isFloatTy(i->ty) ? 1u : 0u;
      vals.clear();
      u32 miss = ~0u;
      for (Block* p : b->preds) {
        Inst* v = preLoads[at + vals.n].from;
        if (v && v->dead)
          v = nullptr;
        if (!v) {
          Inst* eb = phiAd ? base->args[vals.n] : base;
          bool epure = phiAd ? (isC(eb) || eb->op == Op::Global) : pureAd;
          bool canSplit = p->succs.n > 1 && header && p->id < domIn.n && !dominates(b, p) &&
                          p->term()->op == Op::CondBr && p->term()->tgt[0] != p->term()->tgt[1];
          if (miss != ~0u || p == b || eb->dead || (phiAd && isC(eb)) || (p->succs.n != 1 && !canSplit) ||
              !(epure || dom(eb->bb, p)) || hoisted[cls] >= lim[cls])
            break;
          miss = vals.n;
        }
        vals.push(v);
      }
      if (vals.n != b->preds.n)
        continue;
      if (miss != ~0u) {
        Block* p = b->preds[miss];
        if (p->succs.n > 1) {
          p = splitEdge(b, miss);
          split = true;
        }
        Inst* eb = phiAd ? base->args[miss] : base;
        Inst* pad = eb;
        if (eb->op == Op::Global && !dom(eb->bb, p)) {
          pad = insertAt(p, p->insts.n - 1, Op::Global, eb->ty, i->loc);
          pad->imm = eb->imm;
        } else if (isC(eb) && !dom(eb->bb, p)) {
          pad = insertAt(p, p->insts.n - 1, Op::Const, eb->ty, i->loc);
          pad->imm = eb->imm;
        }
        if (offC) {
          Inst* add = insertAt(p, p->insts.n - 1, Op::Add, IT_W, i->loc, pad);
          addArg(add, constBefore(add, offC->imm, offC->ty));
          pad = add;
        }
        Inst* l = insertAt(p, p->insts.n - 1, Op::Load, i->ty, i->loc);
        l->size = i->size;
        l->sign = i->sign;
        l->tc = i->tc;
        l->aux = i->aux;
        l->imm = i->imm;
        addArg(l, pad);
        vals[miss] = l;
        hoisted[cls]++;
      }
      for (u32 m = 0; m < vals.n; m++) {
        Inst* a = vals[m];
        if (a->op != Op::Store)
          continue;
        Inst* sv = a->args[1];
        if (narrow) {
          Block* p = b->preds[m];
          Inst* ext = insertAt(p, p->insts.n - 1, i->sign ? Op::SExt : Op::ZExt, IT_W, i->loc);
          ext->imm = i->size * 8;
          addArg(ext, sv);
          vals[m] = ext;
        } else {
          vals[m] = sv;
        }
      }
      Inst* q = insertAt(b, 0, Op::Phi, i->ty, i->loc);
      k++;
      for (Inst* v : vals)
        addArg(q, v);
      replace(i, q);
      any = true;
    }
  }
  if (split)
    dominators();
  return any;
}

// the first range of key or a later one that ends at hi or after it
RIVR_NOINLINE u32 Opt::bytesAt(const Vec<Bytes>& v, u32 key, i64 hi) {
  u32 a = 0, b = v.n;
  while (a < b) {
    const u32 m = (a + b) / 2;
    if (v[m].key < key || (v[m].key == key && v[m].hi < hi))
      a = m + 1;
    else
      b = m;
  }
  return a;
}

RIVR_NOINLINE void Opt::bytesAdd(Vec<Bytes>& v, Bytes r) {
  const u32 j = bytesAt(v, r.key, r.lo);
  u32 e = j;
  for (; e < v.n && v[e].key == r.key && v[e].lo <= r.hi; e++) {
    r.lo = std::min(r.lo, v[e].lo);
    r.hi = std::max(r.hi, v[e].hi);
  }
  if (e == j) {
    v.insert(j, r);
    return;
  }
  v[j] = r;
  while (--e > j)
    v.erase(e);
}

RIVR_NOINLINE void Opt::bytesCut(Vec<Bytes>& v, u32 key, i64 lo, i64 hi) {
  for (u32 j = bytesAt(v, key, lo); j < v.n && v[j].key == key && v[j].lo < hi;) {
    const Bytes x = v[j];
    if (x.lo < lo && x.hi > hi)
      v.insert(j + 1, Bytes{key, hi, x.hi});
    if (x.lo < lo)
      v[j++].hi = lo;
    else if (x.hi > hi)
      v[j++].lo = hi;
    else
      v.erase(j);
  }
}

// the written bytes both v and w hold, the read ones either does
RIVR_NOINLINE void Opt::bytesMeet(Vec<Bytes>& v, const Vec<Bytes>& w, Vec<Bytes>& t) {
  t.clear();
  for (u32 i = 0, j = 0; i < v.n || j < w.n;) {
    const u32 key = std::min(i < v.n ? v[i].key : ~0u, j < w.n ? w[j].key : ~0u);
    const bool l = i < v.n && v[i].key == key, r = j < w.n && w[j].key == key;
    if (!byWrites(key)) {
      const Bytes& x = l && (!r || v[i].lo <= w[j].lo) ? v[i++] : w[j++];
      if (t.n && t.back().key == key && x.lo <= t.back().hi)
        t.back().hi = std::max(t.back().hi, x.hi);
      else
        t.push(x);
      continue;
    }
    if (l && r) {
      const i64 lo = std::max(v[i].lo, w[j].lo), hi = std::min(v[i].hi, w[j].hi);
      if (lo < hi)
        t.push(Bytes{key, lo, hi});
    }
    l && (!r || v[i].hi < w[j].hi) ? i++ : j++;
  }
  std::swap(v, t);
}

bool Opt::sameBytes(const Vec<Bytes>& v, const Vec<Bytes>& w) {
  if (v.n != w.n)
    return false;
  for (u32 k = 0; k < v.n; k++)
    if (v[k].key != w[k].key || v[k].lo != w[k].lo || v[k].hi != w[k].hi)
      return false;
  return true;
}

u32 Opt::objKey(Inst* a) {
  Inst* o = addrObj(a);
  return !o ? ~0u : o == &anyObj ? ANY_KEY
                                 : (u32)o->imm * 2 + (o->op == Op::Global);
}

// the key of the object that n bytes at a are in, and the range of its bytes (all if not known)
RIVR_NOINLINE u32 Opt::accessAt(Inst* a, i64 n, i64& lo, i64& hi) {
  u32 key = objKey(a);
  bool exact = key != ~0u && n > 0 && addrBase(a, lo) == addrObj(a) && lo > INT64_MIN / 2 && lo < INT64_MAX / 2;
  if (exact && M->ptrBits < 64) {  // as an offset inside the object
    lo &= (1ll << M->ptrBits) - 1;
    exact = lo <= (1ll << M->ptrBits) - n;
  }
  lo = exact ? lo : INT64_MIN;
  hi = exact ? lo + n : INT64_MAX;
  return key;
}

// backward through block b from its exit set v; with apply, stores whose
// bytes are not read go
RIVR_NOINLINE void Opt::dseBlock(Block* b, const DseOp* ops, u32 nops, Vec<Bytes>& v, bool apply) {
  // what others may read: slots that escaped, globals (all: also the module's own)
  auto reached = [&](bool all) {
    u32 n = 0;
    for (const Bytes& x : v)
      if (!byWrites(x.key) || (x.key & 1 ? !all && globalPrivate(x.key / 2) : slotPrivateAt(x.key / 2, b)))
        v[n++] = x;
    v.n = n;
  };
  auto access = [&](const DseOp& op, bool read) {
    if (byWrites(op.key) == read)
      bytesCut(v, op.key, op.lo, op.hi);
    else
      bytesAdd(v, Bytes{op.key, op.lo, op.hi});
  };
  for (u32 j = 0; j < nops; j++) {
    const DseOp& op = ops[j];
    if (op.kind <= DseOp::ReadReach)
      reached(op.kind == DseOp::Call);
    if (op.kind == DseOp::VolObj || op.kind == DseOp::LoadObj)
      access(op, true);
    if (op.kind != DseOp::Store && op.kind != DseOp::Write)
      continue;
    if (apply && op.kind == DseOp::Store) {
      const bool w = byWrites(op.key);
      const u32 q = bytesAt(v, op.key, w ? op.hi : op.lo + 1);
      const bool in = q < v.n && v[q].key == op.key && v[q].lo < op.hi;
      if (w ? in && v[q].lo <= op.lo : !in) {
        kill(op.i);
        continue;
      }
    }
    access(op, false);
  }
}

// A store is dead where a later one of its block to the same address value, of at least its size,
// comes before anything that may read it (by address and type class).
RIVR_NOINLINE void Opt::deadStoresTo() {
  const u32 BUDGET = 512;
  static thread_local Vec<u32> stSeen;
  static thread_local u32 stGen = 0;
  if (stSeen.n < f->nextId)
    stSeen.resize(f->nextId);
  for (Block* b : rpo) {
    if (!(blkMem[b->id].flags & BM_NONVOL_STORE))
      continue;
    if (stGen > UINT32_MAX - 3) {
      stSeen.fill(0);
      stGen = 0;
    }
    stGen += 2;
    u32 g1 = stGen, g2 = stGen + 1;
    bool anyMulti = false;
    for (Inst* i : b->insts) {
      if (i->dead || i->op != Op::Store || i->vol || (isC(i->args[0]) && !i->args[0]->imm))
        continue;
      u32 id = i->args[0]->id;
      if (stSeen[id] == g1) {
        stSeen[id] = g2;
        anyMulti = true;
      } else if (stSeen[id] != g2)
        stSeen[id] = g1;
    }
    if (!anyMulti)
      continue;
    for (u32 j = 0; j < b->insts.n; j++) {
      Inst* i = b->insts[j];
      if (i->dead || i->op != Op::Store || i->vol || (isC(i->args[0]) && !i->args[0]->imm))
        continue;
      if (stSeen[i->args[0]->id] != g2)
        continue;
      auto covers = [&](Inst* u) {
        return !u->dead && u != i && u->bb == b && u->op == Op::Store && u->args[0] == i->args[0] && u->size >= i->size;
      };
      for (u32 k = j + 1, steps = 0; k < b->insts.n && steps < BUDGET; k++) {
        Inst* u = b->insts[k];
        if (u->dead || u->op == Op::DbgValue)
          continue;
        steps++;
        bool load = u->op == Op::Load || u->op == Op::VLoad;
        if (isMemBarrier(u->op) || isVolatileMem(u) || u->op == Op::LoadTrap || u->op == Op::StoreTrap ||
            (load && mayAlias(i->args[0], i->size, u->args[0], irAccessBytes(u), nullptr, i->tc, u->tc)))
          break;
        if (covers(u)) {
          kill(i);
          break;
        }
      }
    }
  }
  trimVec(stSeen, 262144);
}

void Opt::deadStores() {
  if (f->hasEh || f->hasTraps)
    return;
  ensureBlkMem();
  if (!(fnMemFlags & BM_NONVOL_STORE))
    return;
  dominators();
  slotEscapeAnalysis();
  deadStoresTo();
  u32 nb = f->blocks.n;
  // pre-build flat per-block memory ops (in backward order) and collect stored keys
  Vec<u32>& keys = scrU32b;
  keys.clear();
  Vec<u32>& span = scrU32;
  span.resize(nb * 2);
  dseOps.clear();
  for (Block* b : rpo) {
    u32 start = dseOps.n;
    if (!(blkMem[b->id].flags & (BM_LOAD | BM_STORE | BM_CALL | BM_VOL))) {
      span[b->id * 2] = start;
      span[b->id * 2 + 1] = 0;
      continue;
    }
    for (u32 j = b->insts.n; j-- > 0;) {
      Inst* i = b->insts[j];
      i64 lo = 0, hi = 0;
      if (i->dead)
        continue;
      if ((i->op == Op::MemCopy || i->op == Op::MemSet) && !i->vol) {
        i64 len = isC(i->args[2]) && i->args[2]->imm >= 0 && i->args[2]->imm <= 0x7fffffff ? i->args[2]->imm : -1;
        if (!len)
          continue;
        u32 key = accessAt(i->args[0], len, lo, hi);
        if (lo != INT64_MIN)
          dseOps.push(DseOp{i, key, DseOp::Write, lo, hi});
        if (i->op == Op::MemCopy) {
          key = accessAt(i->args[1], len, lo, hi);
          if (key == ANY_KEY)
            return;
          dseOps.push(DseOp{i, key, key == ~0u ? DseOp::ReadReach : DseOp::LoadObj, lo, hi});
        }
        continue;
      }
      if (isMemBarrier(i->op)) {
        dseOps.push(DseOp{i, 0, DseOp::Call, 0, 0});
        continue;
      }
      bool st = i->op == Op::Store || i->op == Op::VStore;
      if (!st && i->op != Op::Load && i->op != Op::VLoad)
        continue;
      u32 key = accessAt(i->args[0], irAccessBytes(i), lo, hi);
      if (key == ANY_KEY && (!st || i->vol))
        return;
      if (i->vol) {
        dseOps.push(DseOp{i, key, key == ~0u ? DseOp::ReadReach : DseOp::VolObj, INT64_MIN, INT64_MAX});
      } else if (!st) {
        dseOps.push(DseOp{i, key, key == ~0u ? DseOp::ReadReach : DseOp::LoadObj, lo, hi});
      } else if (lo != INT64_MIN) {
        keys.push(key);
        dseOps.push(DseOp{i, key, DseOp::Store, lo, hi});
      }
    }
    span[b->id * 2] = start;
    span[b->id * 2 + 1] = dseOps.n - start;
  }
  if (!keys.n)
    return;
  msort(keys, [](u32 a, u32 b) { return a < b; });
  u32 nk = 0;
  for (u32 k : keys)
    if (!nk || keys[nk - 1] != k)
      keys[nk++] = k;
  keys.resize(nk);
  // plain accesses of other objects do not count
  for (Block* b : rpo) {
    u32 n = 0, &cnt = span[b->id * 2 + 1];
    for (DseOp *p = dseOps.p + span[b->id * 2], *q = p; q < p + cnt; q++) {
      const u32* k = std::lower_bound(keys.begin(), keys.end(), q->key);
      if (q->kind <= DseOp::ReadReach || (k != keys.end() && *k == q->key))
        p[n++] = *q;
    }
    cnt = n;
  }
  if (dseIn.n < nb)
    dseIn.resize(nb);
  Vec<u8>&done = scrByte, &dirty = scrByte2;
  done.assign(nb, 0);
  dirty.assign(nb, 1);
  Vec<Bytes>&v = scrBytes, &t = scrBytes2;
  // the meet of the successors' sets without those not visited yet; at a return the slots
  // are as good as overwritten, where the function ends otherwise as read
  auto exitSet = [&](Block* b) {
    v.clear();
    bool any = false;
    for (Block* s : b->succs) {
      if (!done[s->id])
        continue;
      if (any) {
        bytesMeet(v, dseIn[s->id], t);
        continue;
      }
      for (const Bytes& x : dseIn[s->id])
        v.push(x);
      any = true;
    }
    Inst* r = b->term();
    const bool over = b->succs.n || (r && r->op == Op::Ret);
    if (!any)
      for (u32 k : keys)
        if (!(k & 1) && byWrites(k) == over)
          v.push(Bytes{k, INT64_MIN, INT64_MAX});
  };
  bool stable = false;
  for (u32 pass = 0; pass < 32 && !stable; pass++) {
    stable = true;
    for (u32 k = rpo.n; k-- > 0;) {
      Block* b = rpo[k];
      if (!dirty[b->id])
        continue;
      dirty[b->id] = 0;
      exitSet(b);
      dseBlock(b, dseOps.p + span[b->id * 2], span[b->id * 2 + 1], v, false);
      if (done[b->id] && sameBytes(v, dseIn[b->id]))
        continue;
      stable = false;
      std::swap(dseIn[b->id], v);
      done[b->id] = 1;
      for (Block* p : b->preds)
        dirty[p->id] = 1;
    }
  }
  if (!stable)
    return;
  for (Block* b : rpo) {
    if (!(blkMem[b->id].flags & BM_NONVOL_STORE))
      continue;
    exitSet(b);
    dseBlock(b, dseOps.p + span[b->id * 2], span[b->id * 2 + 1], v, true);
  }
}

// --- combining byte accesses ---

RIVR_NOINLINE u32 Opt::elemOrder(const i64* d, const u32* sh, u32 n, u32 es) {
  u32 seen = 0, le = 1, be = 2;
  for (u32 k = 0; k < n; k++) {
    if (d[k] < 0 || d[k] % (i64)es != 0)
      return 0;
    i64 idx = d[k] / (i64)es;
    if (idx >= (i64)n || (seen >> idx & 1))
      return 0;
    seen |= 1u << idx;
    if (sh[k] != 8 * es * (u32)idx)
      le = 0;
    if (sh[k] != 8 * es * (n - 1 - (u32)idx))
      be = 0;
  }
  return le | be;
}

RIVR_NOINLINE Inst* Opt::insertAt(Block* b, u32 at, Op op, u8 ty, const Loc& loc, Inst* a, Inst* c, Inst* d) {
  changed = true;
  Inst* i = f->emitAt(b, at, op, ty, loc, a, c, d);
  for (u32 k = 0; k < i->args.n; k++)
    readArg(i, k);
  return i;
}

// Lower small constant-size external mem* and str* calls into inline loads,
// stores and comparisons before SROA and inlining (so local byte-pun buffers
// like memcpy(&d, &u, 8) promote into registers and small helpers inline).
RIVR_NOINLINE void Opt::inlineMemCalls() {
  if (M->level < 2)
    return;
  ensureBlkMem();
  if (!(fnMemFlags & BM_CALL))
    return;
  bool mis = (M->features & FT_MISALIGNED) != 0;
  bool vec16 = mis && (M->features & FT_VEC) && M->vec.bytes >= 16 && M->vec.regs >= 8 && !M->vec.align && !M->vec.realign &&
               M->vec.caps[0];
  u32 maxChunk = mis ? M->wordBits / 8 : 1;
  u32 maxCopy = mis ? 8 * maxChunk : 8;
  u32 maxSet = mis && !M->size ? 16 * maxChunk : maxCopy;
  u32 maxMove = mis ? 4 * maxChunk : 8;
  static thread_local const ::Sym sMemcpy = strtab.intern("memcpy");
  static thread_local const ::Sym sMemset = strtab.intern("memset");
  static thread_local const ::Sym sMemmove = strtab.intern("memmove");
  static thread_local const ::Sym sMemcmp = strtab.intern("memcmp");
  static thread_local const ::Sym sStrlen = strtab.intern("strlen");
  static thread_local const ::Sym sStrcpy = strtab.intern("strcpy");
  static thread_local const ::Sym sStpcpy = strtab.intern("stpcpy");
  static thread_local const ::Sym sStrncpy = strtab.intern("strncpy");
  static thread_local const ::Sym sStrcmp = strtab.intern("strcmp");
  static thread_local const ::Sym sStrncmp = strtab.intern("strncmp");
  static thread_local const ::Sym sStrchr = strtab.intern("strchr");

  auto roString = [&](Inst* p, const u8*& data, u64& len) -> bool {
    i64 off = 0;
    if (p->op == Op::Add && isC(p->args[1])) {
      off = p->args[1]->imm;
      p = p->args[0];
    }
    if (p->op != Op::Global || off < 0 || (u32)p->imm >= M->globals.n)
      return false;
    const Global& g = M->globals[(u32)p->imm];
    if (g.sect != Global::RODATA || g.undef || g.refs.n || (u64)off >= g.data.n)
      return false;
    for (u64 k = (u64)off; k < g.data.n; k++) {
      if (g.data[k] == 0) {
        data = g.data.p + off;
        len = k - (u64)off;
        return true;
      }
    }
    return false;
  };
  auto knownReadable = [&](Inst* p, u64 need) -> bool {
    i64 off = 0;
    if (p->op == Op::Add && isC(p->args[1])) {
      off = p->args[1]->imm;
      p = p->args[0];
    }
    if (off < 0)
      return false;
    u64 sz = 0;
    if (p->op == Op::Slot && (u32)p->imm < f->slots.n)
      sz = f->slots[(u32)p->imm].size;
    else if (p->op == Op::Global && (u32)p->imm < M->globals.n && !M->globals[(u32)p->imm].undef)
      sz = M->globals[(u32)p->imm].size;
    return (u64)off <= sz && need <= sz - (u64)off;
  };
  auto onlyEqZero = [](Inst* x, auto& self) -> bool {
    for (Inst* u : x->users) {
      if (u->dead || u->op == Op::DbgValue)
        continue;
      if ((u->op == Op::Eq || u->op == Op::Ne) && (isK(u->args[0], 0) || isK(u->args[1], 0)))
        continue;
      if (u->op == Op::CondBr && u->args[0] == x)
        continue;
      if (u->op == Op::Select && u->args[0] == x && u->args[1] != x && u->args[2] != x)
        continue;
      if ((u->op == Op::SExt || u->op == Op::ZExt) && u->imm >= 32 && self(u, self))
        continue;
      return false;
    }
    return true;
  };

  for (u32 bi = 0; bi < f->blocks.n; bi++) {
    if (!(blkMem[bi].flags & BM_CALL))
      continue;
    Block* b = f->blocks[bi];
    for (u32 j = 0; j < b->insts.n; j++) {
      Inst* i = b->insts[j];
      if (i->dead || i->op != Op::Call || (u32)i->imm >= M->funcs.n)
        continue;
      IRFunc* callee = M->funcs[(u32)i->imm];
      if (callee->blocks.n)
        continue;
      ::Sym nm = callee->name;
      if (i->ty != IT_W)
        continue;
      bool isCopy = nm == sMemcpy && i->args.n == 3;
      bool isSet = nm == sMemset && i->args.n == 3;
      bool isMove = nm == sMemmove && i->args.n == 3;
      bool isCmp = nm == sMemcmp && i->args.n == 3;
      bool isStrlen = nm == sStrlen && i->args.n == 1;
      bool isStrcpy = (nm == sStrcpy || nm == sStpcpy) && i->args.n == 2;
      bool isStrncpy = nm == sStrncpy && i->args.n == 3;
      bool isStrcmp = (nm == sStrcmp && i->args.n == 2) || (nm == sStrncmp && i->args.n == 3);
      bool isStrchr = nm == sStrchr && i->args.n == 2;
      if (!isCopy && !isSet && !isMove && !isCmp && !isStrlen && !isStrcpy && !isStrncpy && !isStrcmp && !isStrchr)
        continue;
      bool allW = true;
      for (Inst* a : i->args)
        allW &= a->ty == IT_W;
      if (!allW)
        continue;

      u32 at = j;
      // the operands first: they insert too, and a call's arguments have no order
      auto ins = [&](Op op, u8 ty, Inst* x, Inst* y = nullptr) { return insertAt(b, at++, op, ty, i->loc, x, y); };
      auto ptrAt = [&](Inst* base, u64 off) -> Inst* {
        if (!off)
          return base;
        Inst* k = insertAt(b, at++, Op::Const, IT_W, i->loc);
        k->imm = canonW((i64)off, M->wordBits);
        Inst* p = insertAt(b, at++, Op::Add, IT_W, i->loc, base, k);
        p->ptr = true;
        return p;
      };
      auto emitConst = [&](i64 val) -> Inst* {
        Inst* c = insertAt(b, at++, Op::Const, IT_W, i->loc);
        c->imm = canonW(val, M->wordBits);
        return c;
      };
      auto forChunk = [&](u64 n, auto&& fn) {
        for (u64 off = 0; off < n;) {
          u32 c = maxChunk;
          while (c > n - off)
            c >>= 1;
          // the rest in one piece that overlaps the one before
          if (mis && c < maxChunk && c < n - off && 2 * c <= n) {
            c *= 2;
            off = n - c;
          }
          fn(off, c);
          off += c;
        }
      };
      auto emitCopy = [&](Inst* dst, Inst* src, u64 n) {
        if (vec16 && n >= 16) {
          Inst* vals[8];
          u64 offs[8];
          u32 nc = 0;
          Inst* vl = emitConst(16);
          for (u64 off = 0; off < n && nc < countof(vals);) {
            if (off + 16 > n)
              off = n - 16;
            Inst* ld = insertAt(b, at++, Op::VLoad, IT_V8, i->loc, ptrAt(src, off), vl);
            ld->size = 1;
            ld->aux = 0;
            ld->tc = TC_ANY;
            vals[nc] = ld;
            offs[nc] = off;
            nc++;
            off += 16;
          }
          for (u32 k = 0; k < nc; k++) {
            Inst* st = insertAt(b, at++, Op::VStore, IT_VOID, i->loc, ptrAt(dst, offs[k]), vals[k]);
            addArg(st, vl);
            st->size = 1;
            st->aux = 0;
            st->tc = TC_ANY;
          }
          return;
        }
        // Load all chunks before storing so memmove is overlap-safe.
        Inst* vals[16];
        u32 sz[16];
        u64 offs[16];
        u32 nc = 0;
        forChunk(n, [&](u64 off, u32 c) {
          if (nc >= countof(vals))
            return;
          Inst* ld = ins(Op::Load, IT_W, ptrAt(src, off));
          ld->size = (u8)c;
          ld->aux = 1;
          ld->tc = TC_ANY;
          vals[nc] = ld;
          sz[nc] = c;
          offs[nc] = off;
          nc++;
        });
        for (u32 k = 0; k < nc; k++) {
          Inst* st = ins(Op::Store, IT_VOID, ptrAt(dst, offs[k]), vals[k]);
          st->size = (u8)sz[k];
          st->aux = 1;
          st->tc = TC_ANY;
        }
      };
      auto emitData = [&](Inst* dst, const u8* src, u64 copyN, u64 totalN) {
        forChunk(totalN, [&](u64 off, u32 c) {
          u64 v = 0;
          for (u32 k = 0; k < c; k++) {
            u64 idx = off + (M->bigEndian ? k : c - 1 - k);
            v = (v << 8) | (idx < copyN ? (u64)src[idx] : 0ull);
          }
          Inst* k = emitConst((i64)v);
          Inst* st = ins(Op::Store, IT_VOID, ptrAt(dst, off), k);
          st->size = (u8)c;
          st->aux = 1;
          st->tc = TC_ANY;
        });
      };
      auto emitSet = [&](Inst* dst, Inst* src, u64 n) {
        bool cst = isC(src);
        u64 cpat = cst ? (u64)(u8)src->imm * 0x0101010101010101ull : 0;
        Inst* vpat = nullptr;
        if (!cst && maxChunk > 1 && n >= 2) {
          Inst* b8 = ins(Op::And, IT_W, src, emitConst(0xff));
          i64 mul = M->wordBits == 64 ? (i64)0x0101010101010101ull : (i64)0x01010101u;
          vpat = ins(Op::Mul, IT_W, b8, emitConst(mul));
        }
        forChunk(n, [&](u64 off, u32 c) {
          Inst* v = cst ? emitConst((i64)(cpat & lowMask(c * 8))) : (vpat ? vpat : src);
          Inst* st = ins(Op::Store, IT_VOID, ptrAt(dst, off), v);
          st->size = (u8)c;
          st->aux = 1;
          st->tc = TC_ANY;
        });
      };
      auto emitCmpEq = [&](Inst* a, Inst* bPtr, u64 n) -> Inst* {
        Inst* diff = nullptr;
        Inst *la0 = nullptr, *lb0 = nullptr;
        u32 nc = 0;
        forChunk(n, [&](u64 off, u32 c) {
          Inst* la = ins(Op::Load, IT_W, ptrAt(a, off));
          la->size = (u8)c;
          la->aux = 1;
          la->tc = TC_ANY;
          Inst* lb = ins(Op::Load, IT_W, ptrAt(bPtr, off));
          lb->size = (u8)c;
          lb->aux = 1;
          lb->tc = TC_ANY;
          if (!nc) {
            la0 = la;
            lb0 = lb;
          } else {
            if (nc == 1)
              diff = insertAt(b, at++, Op::Xor, IT_W, i->loc, la0, lb0);
            Inst* x = insertAt(b, at++, Op::Xor, IT_W, i->loc, la, lb);
            diff = insertAt(b, at++, Op::Or, IT_W, i->loc, diff, x);
          }
          nc++;
        });
        return nc == 1 ? insertAt(b, at++, Op::Ne, IT_W, i->loc, la0, lb0)
                       : ins(Op::Ne, IT_W, diff, emitConst(0));
      };

      if (isStrlen) {
        const u8* data;
        u64 len;
        if (!roString(i->args[0], data, len))
          continue;
        Inst* r = emitConst((i64)len);
        j = at;
        replace(i, r);
        continue;
      }
      if (isStrchr) {
        const u8* data;
        u64 len;
        if (!isC(i->args[1]) || !roString(i->args[0], data, len))
          continue;
        u8 ch = (u8)i->args[1]->imm;
        u64 found = len + 1;
        for (u64 k = 0; k <= len; k++) {
          if (data[k] == ch) {
            found = k;
            break;
          }
        }
        Inst* r = found <= len ? ptrAt(i->args[0], found) : emitConst(0);
        j = at;
        replace(i, r);
        continue;
      }
      if (isStrcpy) {
        const u8* data;
        u64 len;
        if (!roString(i->args[1], data, len) || len + 1 > maxCopy)
          continue;
        if (vec16 && len + 1 >= 16)
          emitCopy(i->args[0], i->args[1], len + 1);
        else
          emitData(i->args[0], data, len + 1, len + 1);
        Inst* r = nm == sStpcpy ? ptrAt(i->args[0], len) : i->args[0];
        j = at;
        replace(i, r);
        continue;
      }
      if (isStrncpy) {
        const u8* data;
        u64 slen;
        if (!isC(i->args[2]) || !roString(i->args[1], data, slen))
          continue;
        u64 n = (u64)i->args[2]->imm;
        if (n > maxCopy)
          continue;
        u64 copyN = slen < n ? slen : n;
        if (n) {
          if (vec16 && n >= 16 && copyN == n)
            emitCopy(i->args[0], i->args[1], n);
          else
            emitData(i->args[0], data, copyN, n);
        }
        j = at;
        replace(i, i->args[0]);
        continue;
      }
      if (isStrcmp) {
        bool hasN = i->args.n == 3;
        u64 lim = ~0ull;
        if (hasN) {
          if (!isC(i->args[2]))
            continue;
          lim = (u64)i->args[2]->imm;
          if (lim == 0) {
            Inst* z = emitConst(0);
            j = at;
            replace(i, z);
            continue;
          }
        }
        const u8 *da = nullptr, *db = nullptr;
        u64 la = 0, lb = 0;
        bool ra = roString(i->args[0], da, la);
        bool rb = roString(i->args[1], db, lb);
        if (ra && rb) {
          i64 diff = 0;
          u64 n = (la < lb ? la : lb) + 1;
          if (n > lim)
            n = lim;
          for (u64 k = 0; k < n; k++) {
            if (da[k] != db[k]) {
              diff = (i64)da[k] - (i64)db[k];
              break;
            }
          }
          Inst* r = emitConst(diff);
          j = at;
          replace(i, r);
          continue;
        }
        if (!ra && !rb)
          continue;
        Inst* ptr = ra ? i->args[1] : i->args[0];
        Inst* lit = ra ? i->args[0] : i->args[1];
        u64 slen = ra ? la : lb;
        if (slen == 0) {
          Inst* ld = insertAt(b, at++, Op::Load, IT_W, i->loc, ptr);
          ld->size = 1;
          ld->sign = false;
          ld->tc = TC_ANY;
          Inst* r = ra ? ins(Op::Sub, IT_W, emitConst(0), ld) : ld;
          j = at;
          replace(i, r);
          continue;
        }
        u64 cmpN = slen + 1;
        if (cmpN > lim)
          cmpN = lim;
        if (cmpN > maxMove || !onlyEqZero(i, onlyEqZero) || !knownReadable(ptr, cmpN))
          continue;
        Inst* res = emitCmpEq(ptr, lit, cmpN);
        j = at;
        replace(i, res);
        continue;
      }

      Inst *dst = i->args[0], *src = i->args[1], *len = i->args[2];
      if (!isC(len))
        continue;
      u64 n = (u64)len->imm;
      if (n == 0) {
        if (isCmp) {
          Inst* z = emitConst(0);
          j = at;
          replace(i, z);
        } else {
          replace(i, dst);
        }
        continue;
      }
      if (isCmp) {
        if (n > maxMove || !onlyEqZero(i, onlyEqZero))
          continue;
        Inst* res = emitCmpEq(dst, src, n);
        j = at;
        replace(i, res);
        continue;
      }
      bool okVarSet = n == 1 || (n >= 4 && (!mis || (M->features & FT_MUL)));
      if ((isCopy && n > maxCopy) || (isMove && n > maxMove) || (isSet && (n > maxSet || (!isC(src) && !okVarSet))))
        continue;
      if (isSet)
        emitSet(dst, src, n);
      else
        emitCopy(dst, src, n);
      j = at;
      replace(i, dst);
    }
  }
}

// an or/add-tree of shifted 1/2/4-byte loads from consecutive addresses is one
// wide load, byte swapped when byte order is not the target's (multi-byte
// elements in native order, or each swapped in the other order); it may be
// misaligned (aux 1), which expansion handles. Disjoint bitfields (verified
// by elemOrder) have zero carries so Add and Or are equivalent.
RIVR_NOINLINE void Opt::combineLoads(Block* b) {
  Vec<Inst*>&leaves = scrInsts, &stack = scrInsts2;
  u32 clean = ~0u;  // no store or call from there to the last sum looked at
  for (u32 j = b->insts.n; j--;) {
    Inst* r = b->insts[j];
    if (r->dead || (r->op != Op::Or && r->op != Op::Add) || r->ty != IT_W || !irRealUsers(r, 1))
      continue;
    leaves.clear();
    stack.clear();
    stack.push(r);
    while (stack.n && leaves.n + stack.n <= WIDE_BYTES) {  // each on the stack has a leaf
      Inst* x = stack.back();
      stack.pop();
      if ((x->op == Op::Or || x->op == Op::Add) && (x == r || (irSoleUser(x) && x->bb == b))) {
        stack.push(x->args[0]);
        stack.push(x->args[1]);
      } else
        leaves.push(x);
    }
    u32 n = leaves.n;
    if (stack.n || (n != 2 && n != 4 && n != 8) || n * 8 > M->wordBits)
      continue;
    Inst* ld[WIDE_BYTES];
    ScaledAddr base;
    i64 off[WIDE_BYTES], o0 = INT64_MAX;
    u32 sh[WIDE_BYTES], es = 0, swapped = 0;
    bool ok = true;
    for (u32 k = 0; k < n && ok; k++) {
      // zero extensions keep a shifted element that fits their width
      Inst* x = leaves[k];
      u32 zw = 64;
      sh[k] = 0;
      for (; x->op == Op::ZExt; x = x->args[0])
        if (x->imm < zw)
          zw = (u32)x->imm;
      if (x->op == Op::Shl && isC(x->args[1]) && x->args[1]->imm >= 0 && x->args[1]->imm < 64) {
        sh[k] = (u32)x->args[1]->imm;
        x = x->args[0];
      }
      for (; x->op == Op::ZExt; x = x->args[0])
        if (x->imm < zw)
          zw = (u32)x->imm;
      if (x->op == Op::Bswap && x->args[0]->op == Op::Load && x->imm == 8 * x->args[0]->size) {
        swapped++;
        x = x->args[0];
      }
      ok = x->op == Op::Load && !x->vol && (x->size == 1 || x->size == 2 || x->size == 4) &&
           (!es || x->size == es) && !x->sign && x->ty == IT_W && x->bb == b && sh[k] + 8u * x->size <= zw;
      if (!ok)
        break;
      es = x->size;
      ScaledAddr a = decomposeScaledAddr(x->args[0], true);
      ok = !base.base || a.near(base);
      base = a;
      off[k] = a.off;
      ld[k] = x;
      if (off[k] < o0)
        o0 = off[k];
    }
    if (!ok || n * es > WIDE_BYTES || n * es * 8 > M->wordBits || (swapped && swapped != n))
      continue;
    u32 first = 0;
    bool of = false;
    for (u32 k = 0; k < n && !of; k++)
      of = __builtin_sub_overflow(off[k], o0, &off[k]), first = off[k] ? first : k;
    if (of)
      continue;
    u32 order = elemOrder(off, sh, n, es);
    // (without misaligned accesses the expansion loads bytes, more than these)
    if (!order || (es > 1 && (((order == 2) != M->bigEndian) != (swapped != 0) || !(M->features & FT_MISALIGNED))))
      continue;
    // no store or call from the first load on
    if (j < clean) {
      if (stretchOf.n < f->nextId)
        stretchOf.resize(f->nextId);
      if (!++stretch) {
        stretchOf.assign(stretchOf.n, 0);
        stretch = 1;
      }
      for (clean = j; clean && !clobbers(b->insts[clean - 1]); clean--)
        stretchOf[b->insts[clean - 1]->id] = stretch;
    }
    for (u32 k = 0; k < n; k++)
      ok &= stretchOf[ld[k]->id] == stretch;
    if (!ok)
      continue;
    u32 at = j;
    Inst* l = insertAt(b, at++, Op::Load, IT_W, r->loc);
    l->size = (u8)(n * es);
    l->aux = 1;
    addArg(l, ld[first]->args[0]);
    Inst* v = l;
    if (swapped || (es == 1 && (order == 2) != M->bigEndian)) {
      v = insertAt(b, at++, Op::Bswap, IT_W, r->loc);
      v->imm = 8 * n * es;
      addArg(v, l);
    }
    replace(r, v);
  }
}

// consecutive 1/2/4-byte stores of one value shifted by multiples of element
// width are one wide store (byte swapped when es == 1 and order differs)
RIVR_NOINLINE void Opt::combineStores(Block* b) {
  Vec<Inst*>& g = scrInsts;
  for (u32 j = 0; j < b->insts.n; j++) {
    Inst* s = b->insts[j];
    if (s->dead || s->op != Op::Store || s->vol || (s->size != 1 && s->size != 2 && s->size != 4) || s->args[1]->ty != IT_W)
      continue;
    u32 es = s->size;
    auto source = [es](Inst* st, u32& t) {
      Inst* v = st->args[1];
      // Before narrowing, a narrow store may still have an explicit cast.
      if ((v->op == Op::ZExt || v->op == Op::SExt) && v->imm >= 8 * es && v->args[0]->ty == IT_W)
        v = v->args[0];
      t = 0;
      if ((v->op == Op::ShrL || v->op == Op::ShrA) && isC(v->args[1]) && v->args[1]->imm >= 0 && v->args[1]->imm < 64) {
        t = (u32)v->args[1]->imm;
        v = v->args[0];
      }
      return v;
    };
    u32 t0;
    Inst* v = source(s, t0);
    i64 off[WIDE_BYTES];
    ScaledAddr base = decomposeScaledAddr(s->args[0], true);
    off[0] = base.off;
    g.clear();
    g.push(s);
    u32 maxN = WIDE_BYTES / es;
    u32 last[WIDE_BYTES] = {j};
    for (u32 q = j + 1; q < b->insts.n && g.n < maxN; q++) {
      Inst* y = b->insts[q];
      if (y->dead)
        continue;
      if (y->op == Op::Load || y->op == Op::VLoad || clobbers(y)) {
        u32 t;
        if (y->op != Op::Store || y->vol || y->size != es || y->args[1]->ty != IT_W || source(y, t) != v)
          break;
        ScaledAddr a = decomposeScaledAddr(y->args[0], true);
        if (!a.near(base))
          break;
        off[g.n] = a.off;
        last[g.n] = q;
        g.push(y);
      }
    }
    for (u32 n = maxN; n >= 2; n /= 2) {
      if (n > g.n || n * es * 8 > M->wordBits)
        continue;
      i64 rel[WIDE_BYTES], o0 = INT64_MAX;
      u32 sh[WIDE_BYTES];
      for (u32 k = 0; k < n; k++) {
        source(g[k], sh[k]);
        if (off[k] < o0)
          o0 = off[k];
      }
      u32 first = 0;
      bool of = false;
      for (u32 k = 0; k < n && !of; k++)
        of = __builtin_sub_overflow(off[k], o0, &rel[k]), first = rel[k] ? first : k;
      if (of)
        continue;
      u32 order = elemOrder(rel, sh, n, es);
      // (without misaligned accesses the expansion stores bytes, more than these)
      if (!order || (es > 1 && ((order == 2) != M->bigEndian || !(M->features & FT_MISALIGNED))))
        continue;
      // the wide store takes the place of the last narrow store
      u32 at = last[n - 1] + 1;
      Inst* val = v;
      if (es == 1 && (order == 2) != M->bigEndian) {
        val = insertAt(b, at++, Op::Bswap, IT_W, s->loc);
        val->imm = 8 * n;
        addArg(val, v);
      }
      Inst* w = insertAt(b, at, Op::Store, IT_VOID, s->loc);
      w->size = (u8)(n * es);
      w->aux = 1;
      addArg(w, g[first]->args[0]);
      addArg(w, val);
      for (u32 k = 0; k < n; k++)
        kill(g[k]);
      break;
    }
  }
}

// Consecutive bytes or halfwords that are only copied move as one wide load,
// at the last of their loads, and one wide store, at the last of their
// stores; their order in memory stays, whatever the byte order.
RIVR_NOINLINE void Opt::combineCopies(Block* b) {
  if (!(M->features & FT_MISALIGNED))
    return;
  constexpr u32 SPAN = 128;  // instructions from the first load to the last store
  auto copied = [b](Inst* s) -> Inst* {
    Inst* v = s->args[1];
    if (keepsBits(v, 8 * s->size) && irSoleUser(v))
      v = v->args[0];
    return v->op == Op::Load && !v->vol && v->size == s->size && v->ty == IT_W && v->bb == b && irSoleUser(v) ? v : nullptr;
  };
  Vec<Inst*>& g = scrInsts;
  for (u32 j = 0; j < b->insts.n; j++) {
    Inst* s = b->insts[j];
    if (s->dead || s->op != Op::Store || s->vol || s->size > 2)
      continue;
    Inst* ld[WIDE_BYTES] = {copied(s)};
    if (!ld[0])
      continue;
    u32 es = s->size, maxN = M->wordBits / 8 / es, last[WIDE_BYTES] = {j};
    i64 off[WIDE_BYTES];
    ScaledAddr to = decomposeScaledAddr(s->args[0], true), from = decomposeScaledAddr(ld[0]->args[0], true);
    off[0] = to.off;
    g.clear();
    g.push(s);
    for (u32 q = j + 1; q < b->insts.n && g.n < maxN; q++) {
      Inst* y = b->insts[q];
      if (y->dead)
        continue;
      if (y->op == Op::Load && !y->vol) {
        bool hit = false;
        for (Inst* x : g)
          hit |= mayAlias(x->args[0], es, y->args[0], y->size, b);
        if (hit)
          break;
      } else if (y->op == Op::Load || y->op == Op::VLoad || clobbers(y)) {
        Inst* l = y->op == Op::Store && !y->vol && y->size == es ? copied(y) : nullptr;
        if (!l)
          break;
        ScaledAddr d = decomposeScaledAddr(y->args[0], true), a = decomposeScaledAddr(l->args[0], true);
        if (!d.near(to) || !a.near(from) || (u64)a.off - (u64)d.off != (u64)from.off - (u64)to.off)
          break;
        ld[g.n] = l;
        off[g.n] = d.off;
        last[g.n] = q;
        g.push(y);
      }
    }
    for (u32 n = maxN; n >= 2; n /= 2) {
      if (n > g.n)
        continue;
      u32 first = 0, seen = 0;
      for (u32 k = 1; k < n; k++)
        if (off[k] < off[first])
          first = k;
      for (u32 k = 0; k < n; k++) {
        u64 d = (u64)off[k] - (u64)off[first];
        if (d % es == 0 && d / es < n)
          seen |= 1u << (d / es);
      }
      if (seen != (1u << n) - 1)
        continue;
      // from the first load to the last one only stores of the group, which
      // do not write what later ones read
      u32 rem = n, at = 0;
      for (u32 q = last[n - 1], steps = 0; q-- > 0 && rem && steps < SPAN;) {
        Inst* y = b->insts[q];
        if (y->dead || y->op == Op::DbgValue)
          continue;
        steps++;
        bool load = false, store = false;
        for (u32 k = 0; k < n; k++)
          load |= y == ld[k], store |= y == g[k];
        if (load) {
          at = at ? at : q + 1;
          rem--;
        } else if (at && !store && clobbers(y))
          break;
      }
      if (rem)
        continue;
      Inst* l = insertAt(b, at, Op::Load, IT_W, s->loc, ld[first]->args[0]);
      Inst* w = insertAt(b, last[n - 1] + 2, Op::Store, IT_VOID, s->loc, g[first]->args[0], l);
      l->size = w->size = (u8)(n * es);
      l->aux = w->aux = 1;
      for (u32 k = 0; k < n; k++)
        kill(g[k]);
      break;
    }
  }
}

// A run of stores of integer constants at one base plus constants, with
// no other memory access between, writes known bytes: they are stored
// again with the fewest wide stores (later stores override earlier ones),
// at the run's last store. Without misaligned accesses only aligned ones.
RIVR_NOINLINE void Opt::combineConstStores(Block* b) {
  u32 wb = M->wordBits / 8;
  Vec<Inst*>& run = scrInsts2;
  run.clear();
  Vec<i16>& bytes = scrI16;
  bytes.clear();
  for (u32 j = 0; j <= b->insts.n; j++) {
    Inst* s = j < b->insts.n ? b->insts[j] : nullptr;
    if (s && s->dead)
      continue;
    i64 o;
    bool cst = s && s->op == Op::Store && !s->vol && isC(s->args[1]) &&
               ((s->args[1]->ty == IT_W && s->size <= wb) ||
                (isFloatTy(s->args[1]->ty) && s->size <= 8 && s->size == floatBits(s->args[1]->ty) / 8));
    Inst* base = cst ? addrBase(s->args[0], o) : nullptr;
    i64 o0;
    if (cst && run.n && base == addrBase(run[0]->args[0], o0)) {
      run.push(s);
      continue;
    }
    bool mem = s && (s->op == Op::Load || s->op == Op::VLoad || clobbers(s) || s->op == Op::VStore);
    if (!s || mem) {
      if (run.n > 1)
        j = flushConst(b, run, bytes, j);
      run.clear();
      if (cst)
        run.push(s);
    }
  }
}

// the stores of run as wide ones; returns the scan position after them
RIVR_NOINLINE u32 Opt::flushConst(Block* b, Vec<Inst*>& run, Vec<i16>& bytes, u32 j) {
  u32 wb = M->wordBits / 8;
  i64 lo = INT64_MAX, hi = INT64_MIN, o;
  Inst* base = addrBase(run[0]->args[0], o);
  for (Inst* s : run) {
    addrBase(s->args[0], o);
    if (o < lo)
      lo = o;
    i64 end = 0;
    if (__builtin_add_overflow(o, (i64)s->size, &end))
      return j;
    if (end > hi)
      hi = end;
  }
  if ((u64)hi - (u64)lo > 4096)
    return j;
  bytes.assign((u32)((u64)hi - (u64)lo), -1);
  for (Inst* s : run) {
    addrBase(s->args[0], o);
    for (u32 k = 0; k < s->size; k++) {
      u32 sh = M->bigEndian ? 8 * (s->size - 1 - k) : 8 * k;
      bytes[(u32)((u64)o - (u64)lo) + k] = (i16)((u64)s->args[1]->imm >> sh & 255);
    }
  }
  // alignment of the base, for targets without misaligned accesses
  u32 balign = baseAlign(*M, f, base);
  bool mis = M->features & FT_MISALIGNED;
  bool vec16 = (M->features & FT_VEC) && M->vec.bytes >= 16 && M->vec.regs >= 16 && !M->vec.realign && M->vec.caps[0];
  Vec<Pair<i64, u32>> plan;
  for (u32 k = 0; k < bytes.n;) {
    if (bytes[k] < 0) {
      k++;
      continue;
    }
    if (vec16 && k + 16 <= bytes.n && ((!M->vec.align && mis) || (balign >= 16 && (lo + k) % 16 == 0))) {
      bool unif = true;
      for (u32 q = 1; unif && q < 16; q++)
        unif = bytes[k + q] == bytes[k];
      if (unif) {
        plan.push(makePair((i64)k, 16u));
        k += 16;
        continue;
      }
    }
    u32 n = wb;
    for (; n > 1; n /= 2) {
      bool ok = k + n <= bytes.n;
      for (u32 q = 0; ok && q < n; q++)
        ok = bytes[k + q] >= 0;
      if (ok && !mis)
        ok = balign >= M->accessAlign(n) && (lo + k) % M->accessAlign(n) == 0;
      if (ok)
        break;
    }
    plan.push(makePair((i64)k, n));
    k += n;
  }
  if (plan.n >= run.n)
    return j;
  u32 at = 0;
  while (b->insts[at] != run.back())
    at++;
  at++;
  u32 at0 = at;
  i16 lastB = -1;
  Inst *lastSp = nullptr, *lastVl = nullptr;
  for (auto& p : plan) {
    i64 off = lo + p.first;
    Inst* a = base;
    if (off) {
      Inst* c = insertAt(b, at++, Op::Const, IT_W, run.back()->loc);
      c->imm = canonW(off, M->wordBits);
      a = insertAt(b, at++, Op::Add, IT_W, run.back()->loc, base, c);
    }
    if (p.second == 16) {
      i16 bv = bytes[(u32)p.first];
      if (!lastSp || bv != lastB) {
        Inst* c = insertAt(b, at++, Op::Const, IT_W, run.back()->loc);
        c->imm = bv;
        lastSp = insertAt(b, at++, Op::VSplat, IT_V8, run.back()->loc, c);
        lastB = bv;
      }
      if (!lastVl) {
        lastVl = insertAt(b, at++, Op::Const, IT_W, run.back()->loc);
        lastVl->imm = 16;
      }
      Inst* w = insertAt(b, at++, Op::VStore, IT_VOID, run.back()->loc);
      w->size = 1;
      w->aux = balign >= 16 && off % 16 == 0 ? 2 : 0;
      addArg(w, a);
      addArg(w, lastSp);
      addArg(w, lastVl);
      continue;
    }
    u64 v = 0;
    for (u32 q = 0; q < p.second; q++) {
      u32 k = M->bigEndian ? q : p.second - 1 - q;
      v = v << 8 | (u64)bytes[(u32)p.first + k];
    }
    Inst* c = insertAt(b, at++, Op::Const, IT_W, run.back()->loc);
    c->imm = canonW(extConst((i64)v, p.second * 8, false), M->wordBits);
    Inst* w = insertAt(b, at++, Op::Store, IT_VOID, run.back()->loc);
    w->size = (u8)p.second;
    w->aux = mis && (balign < p.second || off % p.second) ? 1 : 0;
    addArg(w, a);
    addArg(w, c);
  }
  for (Inst* s : run)
    kill(s);
  return j + (at - at0);
}

// Floating-point contraction as GCC's -ffp-contract=fast:
// a product whose only use is an add or subtract of its block (also through
// a negation) becomes one fused multiply-add, negated operands FNegs the
// backends fold into fmsub, fnmadd and fnmsub; without FT_FMA, FT_MADD
// (aux 1) also permits the product rounded, as on the R5000 and R10000
bool Opt::fusable(u8 ty) {
  if (ty == IT_F32 || ty == IT_F64 || (ty == IT_F16 && (M->features & FT_F16)))
    return hasFMA(M->features, ty) || (M->features & FT_MADD);
  return isVecFloat(ty) && (M->vec.caps[ty - IT_V8] & VC_FMA);
}

bool Opt::single(Inst* x, Block* b) {
  return irRealUsers(x, 2) == 1 && x->bb == b;
}

// x as a product of i's block used only by i, neg when negated
Inst* Opt::product(Inst* x, Block* b, bool& neg) {
  neg = x->op == Op::FNeg;
  if (neg && single(x, b))
    x = x->args[0];
  return x->op == Op::FMul && single(x, b) ? x : nullptr;
}

// -x before instruction k of b
RIVR_NOINLINE Inst* Opt::negate(Inst* x, Block* b, u32& k) {
  if (x->op == Op::FNeg)
    return x->args[0];
  if (isC(x))
    return constBefore(b->insts[k++], x->imm ^ (i64)(1ull << (floatBits(x->ty) - 1)), x->ty);
  Inst* n = insertAt(b, k, Op::FNeg, x->ty, b->insts[k]->loc, x);
  k++;
  return n;
}

// a scalar accumulator s = s + x * y (including unrolled chains back to a
// loop phi) stays unfused where the CPU model's multiply-add is slower than
// its add: the loop waits on the add, the product runs ahead
RIVR_NOINLINE bool Opt::carried(Inst* i, Inst* c) {
  if (M->latFMA <= M->latFAdd || isVecTy(i->ty))
    return false;
  auto chainOp = [](Op op) { return op == Op::FAdd || op == Op::FSub || op == Op::FMA; };
  Inst* p = c;
  for (u32 step = 0; step < 32 && p->op != Op::Phi; step++) {
    if (p->bb != i->bb || !chainOp(p->op))
      return false;
    if (p->op == Op::FMA) {
      p = p->args[2];
    } else {
      Inst *a = p->args[0], *b = p->args[1];
      bool aok = a->op == Op::Phi || (a->bb == i->bb && chainOp(a->op));
      bool bok = b->op == Op::Phi || (b->bb == i->bb && chainOp(b->op));
      if (!aok && !bok)
        return false;
      p = aok ? a : b;
    }
  }
  if (p->op != Op::Phi)
    return false;
  // only suppress FMA in tight innermost loops (direct or empty-latch backedge)
  bool tight = false;
  for (Block* s : i->bb->succs) {
    if (s == p->bb) {
      tight = true;
      break;
    }
    Inst* st = s->term();
    if (s->preds.n == 1 && st && st->op == Op::Br && st->tgt[0] == p->bb) {
      bool empty = true;
      for (Inst* x : s->insts)
        if (!x->dead && x != st && x->op != Op::DbgValue) {
          empty = false;
          break;
        }
      if (empty) {
        tight = true;
        break;
      }
    }
  }
  if (!tight)
    return false;
  Inst* cur = i;
  for (u32 step = 0; step < 32; step++) {
    for (Inst* a : p->args)
      if (a == cur)
        return true;
    Inst* next = nullptr;
    for (Inst* u : cur->users)
      if (!u->dead && u->bb == i->bb && chainOp(u->op)) {
        next = u;
        break;
      }
    if (!next)
      return false;
    cur = next;
  }
  return false;
}

void Opt::contract() {
  for (Block* b : f->blocks)
    for (u32 k = 0; k < b->insts.n; k++) {
      Inst* i = b->insts[k];
      if (i->dead || (i->op != Op::FAdd && i->op != Op::FSub) || !fusable(i->ty))
        continue;
      bool sub = i->op == Op::FSub, neg;
      for (u32 j = 0; j < 2; j++) {
        Inst* m = product(i->args[j], b, neg);
        if (!m)
          continue;
        Inst *x = m->args[0], *y = m->args[1], *c = i->args[1 - j];
        if (carried(i, c) || (M->vec.splatAdd && c->op == Op::VSplat))
          break;
        if (neg != (sub && j == 1)) {
          if (isC(y) || y->op == Op::FNeg)
            std::swap(x, y);
          x = negate(x, b, k);
        }
        if (sub && j == 0)
          c = negate(c, b, k);
        dropArgs(i);
        i->op = Op::FMA;
        i->aux = !isVecTy(i->ty) && !hasFMA(M->features, i->ty);
        addArg(i, x);
        addArg(i, y);
        addArg(i, c);
        changed = true;
        break;
      }
    }
}
