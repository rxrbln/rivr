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
  Vec<u8> folded;   // compares merged into their conditional branch
  Vec<u32> tables;  // by block: the block of its jump table's entries
  MBlock* cb = nullptr;

  // address() reads folded, also from a backend's analysis before run()
  ISel(IRModule& m, IRFunc& fn, MFunc& out) : M(m), f(fn), mf(out) { folded.resize(fn.nextId); }
  virtual ~ISel() {}

  // folded[] codes: 1 a condition its branch or selects compute, 2 an
  // extension its operand's 32-bit form computes (or a step its access's
  // update form), 3 a load its user reads from memory, 4 a load or
  // operation its store updates memory with, 5 a negation its fused
  // multiply-add takes (or a multiply-add its negation computes), 6 a bit
  // mask its compare with 0 tests, 7 a part of a condition its user
  // computes (prepare), 8 a not its logical user takes or a logical
  // operation its not inverts, 9 a mask, shift or extension its bit field
  // insertion takes, 10 a shift, not, mask or extension its single bit
  // operation takes
  enum : u8 { F_COND = 1,
              F_EXT32 = 2,
              F_MEM = 3,
              F_RMW = 4,
              F_NEG = 5,
              F_AND = 6,
              F_PART = 7,
              F_NOT = 8,
              F_INS = 9,
              F_BIT = 10 };
  u32 newV(u8 cls = RC_INT) { return mf.newVreg(cls); }
  u32 line = 0;
  u32 file = 0;
  u32 site = 0;
  void put(MInst m) {
    m.line = line;
    m.file = file;
    m.site = site;
    if (flagsCond && !(m.flags & MF_DBG) && writesFlags(m))
      flagsCond = nullptr;
    cb->insts.push(m);
  }
  // Condition flags shared by the users of one compare: flagsCond's
  // compare set them (true where condition flagsCc holds) and no
  // instruction since wrote them. A target opts in with Target::flagsRes,
  // the flags resource its schedInfo reports (so scheduling and the
  // allocation's rewrites see them), and its selection setting tgt and
  // asking flagsHold before a compare, flagsSet after.
  Target* tgt = nullptr;
  Inst* flagsCond = nullptr;
  u8 flagsCc = 0;
  bool writesFlags(const MInst& m) {
    SchedInfo s;
    tgt->schedInfo(m, s);
    for (u32 r : s.defs)
      if (r == tgt->flagsRes())
        return true;
    Vec<u32> uses, defs;
    bool clob = false;
    tgt->operands(m, uses, defs, clob);
    return clob || s.cls == OC_NONE;
  }
  bool flagsHold(Inst* c, u8& cc) {
    if (!c || flagsCond != c)
      return false;
    cc = flagsCc;
    return true;
  }
  void flagsSet(Inst* c, u8 cc) {
    if (!tgt || !tgt->flagsRes())
      return;
    flagsCond = c;
    flagsCc = cc;
  }
  // the register class of a value; vectors in RC_VEC unless the target
  // keeps them in its integer or float registers (IA-64)
  virtual u8 cls(Inst* i) { return isVecTy(i->ty) ? RC_VEC : isFloatTy(i->ty) ? RC_FP
                                                                              : RC_INT; }
  u32 v(Inst* i) {
    if (folded[i->id] >= F_MEM)
      fatal("internal: '%s' is folded into memory operands", opName(i->op));
    if (!vr[i->id])
      vr[i->id] = newV(cls(i));
    return vr[i->id];
  }
  // the calling convention's location of a parameter word (comp/abi.cc)
  const ArgLoc& paramLoc(Inst* arg) { return f.abi.locs[f.abi.locFirst[(u32)arg->imm] + (arg->aux ? arg->aux - 1 : 0)]; }
  // the signature of a direct or indirect (target args[0]) call
  const CallSig& callSig(Inst* call) { return call->op == Op::CallInd ? M.sigs[(u32)call->imm] : M.funcs[(u32)call->imm]->abi; }
  u32 tmp(Inst* phi) {
    if (!ptmp[phi->id])
      ptmp[phi->id] = newV(cls(phi));
    return ptmp[phi->id];
  }
  static bool isC(Inst* i) { return i->op == Op::Const; }
  static bool isK0(Inst* i) { return isC(i) && !isFloatTy(i->ty) && !i->imm; }
  // the AddC or SubC reading the carry of s, right after it (comp/expand.cc)
  static Inst* carryUser(Inst* s) {
    for (Inst* u : s->users)
      if ((u->op == ::Op::AddC || u->op == ::Op::SubC) && u->args[2] == s)
        return u;
    return nullptr;
  }

  // --- addresses: base (a value or a stack slot) + (index << shift) + disp ---
  struct Addr {
    Inst* base = nullptr;
    i32 slot = -1;
    Inst* index = nullptr;
    u32 shift = 0;
    i64 disp = 0;
  };

  // what the target's loads and stores of size bytes take: index shifts
  // (bit s for index << s, 0 for no indexed mode), whether a displacement
  // or a stack slot base goes with an index, and which displacements fit
  virtual u32 indexShifts(u32 size) { return M.addr.shiftsOf(size); }
  virtual bool indexDisp() { return M.addr.indexDisp; }
  virtual bool dispOk(i64 d) { return true; }

  // x only feeds addresses: additions, shifts that only do, and memory
  // accesses at x (debug markers aside); else x is computed anyway, and
  // folding its constant into a displacement would keep its operand live
  static bool onlyAddresses(Inst* x) {
    for (Inst* u : x->users) {
      if (u->op == Op::DbgValue || u->op == Op::Add)
        continue;
      if (u->op == Op::Shl && u->args[0] == x && isC(u->args[1]) && onlyAddresses(u))
        continue;
      bool mem = u->op == Op::Load || u->op == Op::VLoad || u->op == Op::Store || u->op == Op::VStore;
      if (!mem || u->args[0] != x || (u->args.n > 1 && u->args[1] == x))
        return false;
    }
    return true;
  }
  // constant terms of an add chain go to d while they fit; below the top
  // (the value an address or lea computes) only of sums nothing else needs
  Inst* peel(Inst* a, i64& d, bool top = false) {
    while (a->op == Op::Add && isC(a->args[1]) && (top || onlyAddresses(a)) && !condUser(a) && dispOk(d + a->args[1]->imm)) {
      top = false;
      d += a->args[1]->imm;
      a = a->args[0];
    }
    return a;
  }
  static bool stepped(Inst* a) {
    for (Inst* u : a->users)
      if (u->op == Op::Phi)
        return true;
    return false;
  }
  // the address a as the target can encode it, for an access of size bytes
  // an instruction a user absorbs (AArch64 madd), without a register of
  // its own, so no address takes it as the index
  virtual bool absorbed(Inst*) { return false; }
  Addr address(Inst* a, u32 size, bool self = false) {
    Addr r;
    Inst* top = a;
    // an induction step is computed anyway: an access (not self, the sum
    // itself) takes it, so its operand need not live on (and an update
    // form may compute it)
    a = peel(a, r.disp, self || !stepped(a));
    if (a->op == Op::Slot) {
      r.slot = (i32)a->imm;
      return r;
    }
    r.base = a;
    // the step an update form computes is the base, its operands need not live on
    if (a->op == Op::Add && folded[a->id] == F_EXT32)
      return r;
    if (foldsData && a->op == Op::Add)
      a = peelData(a, r.disp, a == top);
    r.base = a;
    u32 shifts = indexShifts(size);
    if (!shifts || a->op != Op::Add || condUser(a))
      return r;
    // a sum with a constant left whole (needed elsewhere) is the base
    if (isC(a->args[1]) && dispOk(r.disp + a->args[1]->imm))
      return r;
    for (u32 k = 0; k < 2; k++) {
      // a shifted operand is the index, a slot only a base
      Inst *x = a->args[k], *b = a->args[1 - k];
      u32 s = 0;
      if (x->op == Op::Shl && isC(x->args[1]) && (u64)x->args[1]->imm < 32) {
        s = (u32)x->args[1]->imm;
        x = x->args[0];
      } else if (!k && a->args[1]->op == Op::Shl)
        continue;
      // an unsupported shift stays an instruction, its result the index
      if (!(shifts >> s & 1)) {
        if (!(shifts & 1))
          continue;
        x = a->args[k];
        s = 0;
      }
      if (x->op == Op::Slot)
        continue;
      i64 d = r.disp;
      // (j + c) << s is j << s plus c << s, unless j + c is computed anyway
      // (an induction variable's next value): then j would stay live too
      if (x->op == Op::Add && isC(x->args[1]) && onlyAddresses(x) && indexDisp() && dispOk(d + (i64)((u64)x->args[1]->imm << s))) {
        d += (i64)((u64)x->args[1]->imm << s);
        x = x->args[0];
      }
      if (absorbed(x))
        continue;
      b = peel(b, d);
      if (absorbed(b))
        continue;
      // without displacements a slot base becomes a register, sp + offset
      bool slot = b->op == Op::Slot && indexDisp();
      if (d && !indexDisp())
        continue;
      r.base = slot ? nullptr : b;
      r.slot = slot ? (i32)b->imm : -1;
      r.index = x;
      r.shift = s;
      r.disp = d;
      return r;
    }
    return r;
  }

  // --- update forms (pre- and post-indexed accesses; LLVM's DAGCombiner
  // CombineToPreIndexedLoadStore and CombineToPostIndexedLoadStore): an
  // access at p computes the step u = p + c of its block that is computed
  // anyway: post, the last access at p before u; pre, an access at u as
  // its first use; the step c a constant, or a register s (u = p + s).
  // M.addr has the target's forms, updateOk refines them ---
  struct Update {
    Inst *u = nullptr, *p = nullptr, *s = nullptr;
    i64 c = 0;
    bool pre = false;
  };
  virtual bool updateOk(Inst* m, Inst* u, i64 c, bool pre) {
    bool st = m->op == Op::Store, fp = isFloatTy(st ? m->args[1]->ty : m->ty);
    return isC(u->args[1]) ? M.addr.update(m->size, st, c, pre, fp) : M.addr.updateReg(m->size, st, pre, fp);
  }
  // u = p + step, the step a constant or a register other than p from another block
  bool stepAdd(Inst* u) {
    Inst* s = u->op == Op::Add ? u->args[1] : nullptr;
    return s && (isC(s) || (s != u->args[0] && s->ty == IT_W && s->bb != u->bb && !fixedAddr(s) && !folded[s->id]));
  }
  static i64 stepC(Inst* u) { return isC(u->args[1]) ? u->args[1]->imm : 0; }
  // a field of x that one extract (ubfx, sbfx, ext) takes, lsb + width <=
  // bits: (x >> s) & (2^w - 1), zext or sext of x >> s, (x << l) >> r
  static bool bitField(Inst* i, u32 bits, Inst*& x, u32& lsb, u32& width, bool& sgn) {
    if (i->ty != IT_W || !i->args.n)
      return false;
    Inst* a = i->args[0];
    auto shift = [&](Inst* s, u32& n) {
      bool ok = isC(s->args[1]) && (u64)s->args[1]->imm - 1 < bits - 1;
      n = ok ? (u32)s->args[1]->imm : 0;
      return ok;
    };
    u32 w = 0, l = 0;
    sgn = i->op == Op::SExt;
    if (i->op == Op::And && isC(i->args[1]) && i->args[1]->imm > 0 && !(i->args[1]->imm & (i->args[1]->imm + 1)))
      w = 64 - __builtin_clzll((u64)i->args[1]->imm);
    else if (i->op == Op::ZExt || i->op == Op::SExt)
      w = (u32)i->imm;
    else if ((i->op == Op::ShrL || i->op == Op::ShrA) && a->op == Op::Shl && shift(a, l) && shift(i, lsb) && l <= lsb) {
      x = a->args[0];
      sgn = i->op == Op::ShrA;
      width = bits - lsb;
      lsb -= l;
      return true;
    }
    if (!w || w >= bits || (a->op != Op::ShrL && a->op != Op::ShrA) || !shift(a, lsb))
      return false;
    // the field reaching past the top: a mask of a logical shift or the
    // sign extension of an arithmetic one only repeats the shift
    if (lsb + w > bits && (a->op == Op::ShrL) == !sgn)
      w = bits - lsb;
    x = a->args[0];
    width = w;
    return lsb + w <= bits;
  }

  // --- bit field insertion: i = (x & ~F) | ((y >> off << lsb) & F), F the
  // width ones from lsb, of the low bits (the form's width; y null: the
  // constant field k). Recognized from known bits (zeroAbove, lowBits): an
  // Or, Xor or Add of disjoint operands, a mask of x and the bits of y
  // that shifts, masks and extensions place (or a constant), or the masked
  // merge x ^ ((x ^ y) & F) (S. E. Anderson, Bit Twiddling Hacks). Below
  // the word (32-bit forms of 64-bit targets) up0 and upx tell whether the
  // result's upper bits may be zero or x's; insertOk takes the forms the
  // target encodes ---
  struct Insert {
    Inst *x = nullptr, *y = nullptr;
    u32 bits = 0, lsb = 0, width = 0, off = 0;
    i64 k = 0;
    bool up0 = false, upx = false;
  };
  virtual bool insertOk(const Insert&) { return false; }
  // not a condition its user computes or an operand it reads from memory
  bool inReg(Inst* x) { return !folded[x->id] || folded[x->id] == F_EXT32; }
  static u64 lowOnes(u32 n) { return n >= 64 ? ~0ull : (1ull << n) - 1; }
  // a source candidate: b's bits at V are those of y shifted left by sh
  struct InsSrc {
    Inst* y;
    u64 V;
    i32 sh;
  };
  // the sources of b from the outermost to the deepest, V starting as its
  // bits that may be set
  void insSources(Inst* b, u64 V, Vec<InsSrc>& out) {
    u32 W = M.wordBits;
    u64 all = lowOnes(W);
    i32 sh = 0;
    auto at = [&](u64 m) { return (sh >= 0 ? m << sh : m >> -sh) & all; };
    for (Inst* c = b; V && c->ty == IT_W && (u32)(sh < 0 ? -sh : sh) < W;) {
      out.push(InsSrc{c, V & at(c->zeroAbove ? lowOnes(c->zeroAbove) : all), sh});
      Inst* s = c->args.n ? c->args[0] : nullptr;
      u64 n = s ? (u64)c->args[c->args.n - 1]->imm : 0;
      if (c->op == Op::And && isC(c->args[1]) && !isC(s))
        V &= at(n);
      else if (c->op == Op::Shl && isC(c->args[1]) && n < W) {
        V &= at(all & ~lowOnes((u32)n));
        sh += (i32)n;
      } else if (c->op == Op::ShrL && isC(c->args[1]) && n < W) {
        V &= at(lowOnes(W - (u32)n));
        sh -= (i32)n;
      } else if (c->op == Op::ZExt)
        V &= at(lowOnes((u32)c->imm));
      else if (c->op != Op::SExt || (V & ~at(lowOnes((u32)c->imm))))
        break;
      c = s;
    }
  }
  // a and u have the same bits at m
  static bool sameAt(Inst* a, Inst* u, u64 m) {
    auto ext = [&](Inst* e, Inst* o) {
      return (e->op == Op::ZExt || e->op == Op::SExt) && e->args[0] == o && !(m & ~lowOnes((u32)e->imm));
    };
    return a == u || ext(a, u) || ext(u, a);
  }
  bool bitInsert(Inst* i, Insert& r) {
    if (i->ty != IT_W || (i->op != Op::Or && i->op != Op::Xor && i->op != Op::Add))
      return false;
    u32 W = M.wordBits;
    u64 all = lowOnes(W), dem = i->lowBits ? lowOnes(i->lowBits) : all;
    Vec<InsSrc> src;
    for (u32 k = 0; k < 2; k++) {
      Inst *a = i->args[k], *b = i->args[1 - k], *x = nullptr;
      u64 C = 0, K = 0;
      bool konst = isC(b);
      src.clear();
      if (a->op == Op::And && isC(a->args[1]) && !isC(a->args[0]) && realUsers(a) == 1) {
        x = a->args[0];
        C = (u64)a->args[1]->imm & all;
        if (konst)
          K = (u64)b->imm & all;
        else
          insSources(b, all, src);
      } else if (i->op == Op::Xor && b->op == Op::And && isC(b->args[1]) && b->args[0]->op == Op::Xor && realUsers(b) == 1 &&
                 realUsers(b->args[0]) == 1) {
        Inst* d = b->args[0];
        C = ~(u64)b->args[1]->imm & all;
        for (u32 j = 0; j < 2 && !x; j++)
          if (sameAt(a, d->args[j], ~C & all)) {
            x = a;
            insSources(d->args[1 - j], ~C & all, src);
            // a zero extension of x is a mask of it
            if (a->op == Op::ZExt && a->args[0] == d->args[j] && realUsers(a) == 1) {
              x = d->args[j];
              C &= lowOnes((u32)a->imm);
            }
          }
        konst = false;
      }
      if (!x || !inReg(x) || !inReg(b) || (!konst && !src.n))
        continue;
      u64 xz = x->zeroAbove ? ~lowOnes(x->zeroAbove) & all : 0;
      for (u32 bits = W; bits >= 32; bits = bits == 64 ? 32 : 0) {
        u64 low = lowOnes(bits), up = all & ~low;
        for (u32 c = konst ? 1 : src.n; c-- > 0;) {
          u64 F = (konst ? K : src[c].V) & dem;
          if (konst) {
            F |= ~C & ~xz & dem & low;
            if (F)
              F = lowOnes(64 - __builtin_clzll(F)) & ~lowOnes(__builtin_ctzll(F));
          }
          u32 lsb = F ? __builtin_ctzll(F) : 0, w = F ? 64 - __builtin_clzll(F) - lsb : 0;
          if (!F || F != (lowOnes(lsb + w) & ~lowOnes(lsb)) || (F & up) || (F & C & ~xz & dem) ||
              (~F & low & ~C & ~xz & dem))
            continue;
          i32 off = konst ? 0 : (i32)lsb - src[c].sh;
          if (off < 0 || (u32)off + w > bits || (!konst && !inReg(src[c].y)))
            continue;
          r = Insert();
          r.x = x;
          r.y = konst ? nullptr : src[c].y;
          r.bits = bits;
          r.lsb = lsb;
          r.width = w;
          r.off = (u32)off;
          r.k = konst ? (i64)((K >> lsb) & lowOnes(w)) : 0;
          r.up0 = !(C & ~xz & dem & up);
          r.upx = !(~C & ~xz & dem & up);
          if (insertOk(r))
            return true;
        }
      }
    }
    return false;
  }
  // the insertions of block b, decided before its selection: the operations
  // between them and x or y that only they read are not computed (F_INS)
  Vec<Insert> ins;
  Vec<u32> insAt;  // by instruction: 1 + its insertion in ins
  void absorb(Inst* n, Inst* i, const Insert& r) {
    bool part = n->op == Op::And || n->op == Op::Shl || n->op == Op::ShrL || n->op == Op::ZExt || n->op == Op::SExt || n->op == Op::Xor;
    if (n == r.x || n == r.y || !part || n->bb != i->bb || realUsers(n) != 1 || folded[n->id])
      return;
    folded[n->id] = F_INS;
    for (Inst* a : n->args)
      absorb(a, i, r);
  }
  void insertions(Block* b) {
    if (!M.level)
      return;
    for (Inst* i : b->insts) {
      Insert r;
      if (i->dead || folded[i->id] || bitIdx[i->id] || !bitInsert(i, r))
        continue;
      ins.push(r);
      insAt[i->id] = ins.n;
      for (Inst* a : i->args)
        absorb(a, i, r);
    }
  }
  const Insert* insertAt(Inst* i) { return insAt[i->id] ? &ins[insAt[i->id] - 1] : nullptr; }

  // --- single bits (-O1): x with bit n set, cleared or inverted (x | (1 << n),
  // x & ~(1 << n), x ^ (1 << n)), bit n of x ((x >> n) & 1, logical or
  // arithmetic shift), and x & (1 << n) that only a compare with 0 reads
  // (TEST: bit n in its place is the same to it); n modulo the word as the
  // IR's shifts take it, or a constant bit k. With 1 << n extended from ext
  // bits (32-bit values on 64-bit words), and x extended so too, the result
  // is that extension of the word operation's (ext 0 where it is not needed);
  // cond: i's only user compares it with 0. bitOk takes the forms the target
  // encodes; the shifts, nots and extensions only they read are not computed
  // (F_BIT). LCLR, LISO, LMSK: x & (x - 1), x & -x, x ^ (x - 1) (the lowest
  // set bit cleared, isolated, the mask up to it), of ext bits with x and
  // x - 1 or -x extended alike (sext or zext of the narrow operation) ---
  struct Bit {
    enum Kind : u8 { SET,
                     CLR,
                     INV,
                     EXT,
                     TEST,
                     LCLR,
                     LISO,
                     LMSK };
    Inst *x = nullptr, *n = nullptr;
    u32 k = 0;
    u8 kind = SET, ext = 0;
    bool sgn = false, cond = false;
  };
  virtual bool bitOk(Inst* i, const Bit&) { return false; }
  // n without the extensions and masks that keep the bits of a word's bit number
  Inst* bitNum(Inst* n) {
    u32 W = M.wordBits, lg = __builtin_ctz(W);
    for (;;)
      if ((n->op == Op::ZExt || n->op == Op::SExt) && (u32)n->imm >= lg)
        n = n->args[0];
      else if (n->op == Op::And && isC(n->args[1]) && ((u64)n->args[1]->imm & (W - 1)) == W - 1)
        n = n->args[0];
      else
        return n;
  }
  // b = 1 << n (~(1 << n) with inv), perhaps extended from w bits: n, else null
  static Inst* oneShl(Inst* b, bool inv, u32& w, bool& sgn) {
    w = 0;
    if (b->op == Op::ZExt || b->op == Op::SExt) {
      w = (u32)b->imm;
      sgn = b->op == Op::SExt;
      b = b->args[0];
    }
    if (inv && b->op != Op::Not)
      return nullptr;
    if (inv)
      b = b->args[0];
    return b->op == Op::Shl && isC(b->args[0]) && b->args[0]->imm == 1 ? b->args[1] : nullptr;
  }
  // the lowest set bit operations
  bool lowBit(Inst* i, Inst* x, Inst* b, bool c32, Bit& r) {
    u64 all = lowOnes(M.wordBits);
    if ((x->op == Op::ZExt || x->op == Op::SExt) && b->op == x->op && b->imm == x->imm) {
      r.ext = (u8)x->imm;
      r.sgn = x->op == Op::SExt;
      x = x->args[0];
      b = b->args[0];
    }
    bool dec = b->op == Op::Add && b->args[0] == x && isC(b->args[1]) && ((u64)b->args[1]->imm & all) == all;
    bool neg = (b->op == Op::Sub && isK0(b->args[0]) && b->args[1] == x) || (b->op == Op::Neg && b->args[0] == x);
    if (i->op == Op::And && (dec || neg))
      r.kind = dec ? Bit::LCLR : Bit::LISO;
    else if (i->op == Op::Xor && dec)
      r.kind = Bit::LMSK;
    else
      return false;
    r.x = x;
    // a 32-bit compare with 0 tests the low half
    if (r.cond && c32 && !r.ext) {
      r.ext = 32;
      r.sgn = false;
    }
    return true;
  }
  bool singleBit(Inst* i, Bit& r) {
    if (i->ty != IT_W || (i->op != Op::Or && i->op != Op::Xor && i->op != Op::And))
      return false;
    u32 W = M.wordBits;
    u64 all = lowOnes(W);
    Inst* c = realUsers(i) == 1 ? realUser(i) : nullptr;
    bool eq = c && (c->op == Op::Eq || c->op == Op::Ne) && (isK0(c->args[0]) || isK0(c->args[1]));
    // tested by its compare with 0, or a condition the target tests (F_AND)
    bool cond = i->op == Op::And && c && (eq || folded[i->id] == F_AND);
    bool c32 = eq && c->imm == 32;
    for (u32 j = 0; j < 2; j++) {
      Inst *x = i->args[j], *b = i->args[1 - j];
      r = Bit();
      r.x = x;
      r.cond = cond;
      if (lowBit(i, x, b, c32, r))
        return true;
      r = Bit();
      r.x = x;
      r.cond = cond;
      // (x >> n) & 1; a constant n below an extension's width reads x's bit
      if (i->op == Op::And && isC(b) && ((u64)b->imm & all) == 1 && (x->op == Op::ShrL || x->op == Op::ShrA)) {
        r.kind = Bit::EXT;
        r.x = x->args[0];
        if (!isC(x->args[1])) {
          r.n = bitNum(x->args[1]);
          return true;
        }
        r.k = (u32)x->args[1]->imm & (W - 1);
        while ((r.x->op == Op::ZExt || r.x->op == Op::SExt) && r.k < r.x->imm)
          r.x = r.x->args[0];
        return true;
      }
      if (isC(b) && !isFloatTy(b->ty)) {
        u64 v = (u64)b->imm & all, nv = ~v & all;
        if (i->op != Op::And && isPow2(v))
          r.kind = i->op == Op::Or ? Bit::SET : Bit::INV;
        else if (i->op == Op::And && isPow2(nv))
          r.kind = Bit::CLR;
        else if (i->op == Op::And && cond && isPow2(v) && (!c32 || v >> 32 == 0))
          r.kind = Bit::TEST;
        else
          continue;
        r.k = log2u(r.kind == Bit::CLR ? nv : v);
        return true;
      }
      u32 w;
      bool sgn = false;
      Inst* n = oneShl(b, i->op == Op::And, w, sgn);
      if (n)
        r.kind = i->op == Op::Or ? Bit::SET : i->op == Op::Xor ? Bit::INV
                                                               : Bit::CLR;
      else if (cond && !c32 && (n = oneShl(b, false, w, sgn)))
        r.kind = Bit::TEST;
      else
        continue;
      r.n = bitNum(n);
      // op(ext(x), ext(1 << n)) is ext(op(x, 1 << n)); zero-extended x has
      // nothing to clear or test above w bits
      if (w) {
        bool same = sgn ? x->op == Op::SExt && x->imm <= w : x->zeroAbove && x->zeroAbove <= w;
        if (w >= W || !same || (sgn && r.kind == Bit::TEST))
          continue;
        r.ext = (u8)(sgn || (r.kind != Bit::CLR && r.kind != Bit::TEST) ? w : 0);
        r.sgn = sgn;
        if (i->lowBits && i->lowBits <= w)
          r.ext = 0;
      }
      return true;
    }
    return false;
  }
  // the single bit operations of block b, decided before its selection
  Vec<Bit> bits;
  Vec<u32> bitIdx;  // by instruction: 1 + its operation in bits
  void absorbBit(Inst* p, Inst* i, const Bit& r) {
    if (p == r.x || p == r.n || isC(p) || p->bb != i->bb || realUsers(p) != 1 || folded[p->id])
      return;
    folded[p->id] = F_BIT;
    for (Inst* a : p->args)
      absorbBit(a, i, r);
  }
  void singleBits(Block* b) {
    if (!M.level)
      return;
    for (Inst* i : b->insts) {
      Bit r;
      if (i->dead || (folded[i->id] && folded[i->id] != F_AND) || !singleBit(i, r) || !inReg(r.x) || (r.n && !inReg(r.n)))
        continue;
      // an and its compare tests (F_AND) is a test of the bit there
      if ((folded[i->id] == F_AND && r.kind != Bit::EXT && r.kind != Bit::TEST && (r.kind < Bit::LCLR || !r.cond)) || !bitOk(i, r))
        continue;
      bits.push(r);
      bitIdx[i->id] = bits.n;
      for (Inst* a : i->args)
        absorbBit(a, i, r);
    }
  }
  const Bit* bitAt(Inst* i) { return bitIdx[i->id] ? &bits[bitIdx[i->id] - 1] : nullptr; }
  static bool fixedAddr(Inst* p) { return p->op == Op::Const || p->op == Op::Slot || p->op == Op::Global || p->op == Op::Func; }
  // an upper bound of the unsigned lanes of integer vector x: narrower
  // elements zero-extended, constants, and sums, differences and products of them
  u64 laneMax(Inst* x, u32 depth = 6) {
    u32 bits = 8 * laneBytes(x->ty);
    u64 all = bits >= 64 ? ~0ull : (1ull << bits) - 1, a, b;
    if (!depth)
      return all;
    auto arg = [&](u32 k) { return laneMax(x->args[k], depth - 1); };
    // a constant lane (~0: none)
    auto con = [&](Inst* s) {
      Inst* c = s->op == Op::VSplat ? s->args[0] : s;
      return isC(c) ? (u64)c->imm & all : ~0ull;
    };
    switch (x->op) {
    case Op::VLoad:
    case Op::VUnpack:
      return !x->sign && (x->op == Op::VUnpack || !x->imm) && x->size && x->size < laneBytes(x->ty) ? (1ull << 8 * x->size) - 1 : all;
    case Op::VSplat: return con(x) <= all ? con(x) : all;
    case Op::Add:
      a = arg(0), b = arg(1);
      return a <= all - b ? a + b : all;
    case Op::Sub: return con(x->args[0]) <= all && arg(1) <= con(x->args[0]) ? con(x->args[0]) : all;
    case Op::Mul:
      a = arg(0), b = arg(1);
      return a && b > all / a ? all : a * b;
    case Op::And:
      a = arg(0), b = arg(1);
      return a < b ? a : b;
    case Op::ShrL: return con(x->args[1]) < bits ? arg(0) >> con(x->args[1]) : all;
    // the lane bytes a constant control fills, with those of the or'ed operand
    case Op::VPerm: {
      Inst* c = x->args[1];
      if (c->op != Op::VLoad || c->args[0]->op != Op::Global)
        return all;
      const Global& g = M.globals[(u32)c->args[0]->imm];
      u32 L = bits / 8;
      u64 m = x->args.n > 2 ? arg(2) : 0;
      for (u32 k = 0; k < g.data.n; k++)
        if (g.data[k] < 0x80)
          m |= 0xffull << 8 * (M.bigEndian ? L - 1 - k % L : k % L);
      for (u32 sh = 1; sh < 64; sh *= 2)
        m |= m >> sh;
      return m & all;
    }
    default: return all;
    }
  }
  static bool uses(Inst* x, Inst* v) {
    for (Inst* a : x->args)
      if (a == v)
        return true;
    return false;
  }
  Update findUpdate(Inst* m) {
    Update r;
    Inst* a = m->args[0];
    bool st = m->op == Op::Store;
    if (!M.level || m->vol)
      return r;
    u32 mk = at[m->id];
    if (stepAdd(a) && a->bb == m->bb && !folded[a->id] && !fixedAddr(a->args[0]) && !onlyAddresses(a) &&
        !(st && m->args[1] == a) && updateOk(m, a, stepC(a), true)) {
      u32 ak = at[a->id];
      if (ak < mk) {
        bool first = true;
        for (Inst* x : a->users)
          if (!x->dead && x->op != Op::DbgValue && x->bb == m->bb && at[x->id] > ak && at[x->id] < mk) {
            first = false;
            break;
          }
        if (first) {
          r.u = a;
          r.p = a->args[0];
          r.pre = true;
          return r;
        }
      }
    }
    if (fixedAddr(a))
      return r;
    for (Inst* u : a->users) {
      if (!stepAdd(u) || u->bb != m->bb || u->args[0] != a || folded[u->id] || onlyAddresses(u) ||
          (st && m->args[1] == u) || !updateOk(m, u, stepC(u), false))
        continue;
      u32 uk = at[u->id];
      if (uk <= mk)
        continue;
      bool later = false;
      for (Inst* x : a->users)
        if (!x->dead && (x->op == Op::Load || x->op == Op::Store) && x->args[0] == a && x->bb == m->bb &&
            at[x->id] > mk && at[x->id] < uk) {
          later = true;
          break;
        }
      if (!later) {
        r.u = u;
        r.p = a;
        return r;
      }
    }
    return r;
  }
  // the forms of a block, decided before its selection (a pre-update
  // access computes a step that comes before it): by access, the step
  Vec<Inst*> updStep;
  void updates(Block* b) {
    if (!M.level || !(M.addr.post | M.addr.pre))
      return;
    for (Inst* m : b->insts) {
      updStep[m->id] = nullptr;
      if (m->dead || (m->op != Op::Load && m->op != Op::Store) || folded[m->id] ||
          (m->op == Op::Store && folded[m->args[1]->id] == F_RMW))
        continue;
      Update r = findUpdate(m);
      if (r.u) {
        updStep[m->id] = r.u;
        folded[r.u->id] = F_EXT32;
      }
    }
  }
  Update update(Inst* m) {
    Update r;
    r.u = updStep.n > m->id ? updStep[m->id] : nullptr;
    if (!r.u)
      return r;
    r.pre = m->args[0] == r.u;
    r.p = r.pre ? r.u->args[0] : m->args[0];
    r.c = stepC(r.u);
    r.s = isC(r.u->args[1]) ? nullptr : r.u->args[1];
    updStep[m->id] = nullptr;
    return r;
  }
  // the registers of an update form: the step's from a copy of p, defined
  // and read by the access (loads: value, step; stores: step, then the
  // value in r[2]), a register step the last use r[3]; the target encodes
  // r.c and r.pre
  void updateRegs(MInst& m, const Update& r, bool store) {
    u32 nb = v(r.u);
    copyTo(nb, r.p);
    if (store) {
      m.nd = 1;
      m.nu = 2;
      m.r[2] = m.r[1];
      m.r[0] = m.r[1] = nb;
    } else {
      m.nd = 2;
      m.nu = 1;
      m.r[1] = m.r[2] = nb;
    }
    if (r.s)
      m.r[m.nd + m.nu++] = v(r.s);
  }

  // --- global addresses: a target that folds the low part of a global's
  // address into accesses (MF_DATA: adrp and ldr :lo12:, auipc and ld
  // %pcrel_lo) counts the uses of each global in a stretch of a block
  // without calls. A folded access costs one instruction more, any other use
  // two (the whole address); above two, one address in a register serves
  // them all (the allocator rematerializes it under pressure) ---
  bool foldsData = false;
  // global g plus d folds into an access of size bytes; d is reached from
  // a base register by the access alone
  virtual bool dataFold(Inst* g, i64 d, u32 size) { return false; }
  virtual bool dataNear(i64 d, u32 size) { return dispOk(d); }
  Vec<u32> gMark, gCost, gReg;  // by global: its stretch, cost, shared register
  u32 stretch = 0;
  // constant terms down to a global, taken whole
  Inst* peelData(Inst* a, i64& d, bool top) {
    i64 e = d;
    Inst* x = a;
    while (x->op == Op::Add && isC(x->args[1]) && (top || onlyAddresses(x))) {
      top = false;
      e += x->args[1]->imm;
      x = x->args[0];
    }
    if (x->op != Op::Global || (i64)(i32)e != e)
      return a;
    d = e;
    return x;
  }
  bool shared(Inst* g) {
    u32 k = (u32)g->imm;
    return gMark[k] == stretch && gCost[k] > 2;
  }
  bool dataFolded(Inst* g, i64 d, u32 size) { return dataFold(g, d, size) && (!shared(g) || !dataNear(d, size)); }
  // the register of g's address shared in this stretch (0: none yet), its definition
  u32 dataReg(Inst* g) { return foldsData && g->op == Op::Global && shared(g) ? gReg[(u32)g->imm] : 0; }
  void dataDef(Inst* g, u32 r) {
    if (foldsData && g->op == Op::Global && shared(g))
      gReg[(u32)g->imm] = r;
  }
  void dataUse(Inst* g, u32 c) {
    u32 k = (u32)g->imm;
    if (gMark[k] != stretch) {
      gMark[k] = stretch;
      gCost[k] = 0;
      gReg[k] = 0;
    }
    gCost[k] += c;
  }
  static bool isCall(Inst* i) { return !i->dead && (i->op == Op::Call || i->op == Op::CallInd); }
  void dataCount(Inst* i) {
    bool mem = i->op == Op::Load || i->op == Op::VLoad || i->op == Op::Store || i->op == Op::VStore || i->op == Op::Prefetch;
    for (u32 j = 0; j < i->args.n; j++) {
      Inst* x = i->args[j];
      if (mem && !j) {
        Addr r = address(x, i->size);
        // an index register takes the whole address
        if (r.index && r.index->op == Op::Global)
          dataUse(r.index, 2);
        if (r.slot >= 0 || r.base->op != Op::Global)
          continue;
        bool scalar = (i->op == Op::Load || i->op == Op::Store) && !r.index;
        dataUse(r.base, !scalar || !dataFold(r.base, r.disp, i->size) ? 2 : dataNear(r.disp, i->size) ? 1
                                                                                                      : 0);
      } else if (x->op == Op::Global && !(i->op == Op::Add && !j && isC(i->args[1]) && onlyAddresses(i))) {
        dataUse(x, 2);
      }
    }
  }
  // the uses from instruction k of b on to its next call
  void dataStretch(Block* b, u32 k) {
    stretch++;
    for (; k < b->insts.n; k++) {
      Inst* i = b->insts[k];
      if (!i->dead && i->op != Op::DbgValue)
        dataCount(i);
      if (isCall(i))
        return;
    }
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
    if (i->id >= vr.n || !vr[i->id])
      return;
    u32 r = vr[i->id], n = cb->insts.n;
    bool any = false;
    for (u32 k = from; k < n; k++) {
      MInst& m = cb->insts[k];
      if (m.flags & MF_DBG)
        continue;
      bool def = m.nd && m.r[0] == r, use = false;
      for (u32 j = m.nd; j < (u32)m.nd + m.nu; j++)
        use |= m.r[j] == r;
      if (!def) {
        if (use)
          return;
        continue;
      }
      bool last = true;
      for (u32 j = k + 1; j < n; j++)
        if (cb->insts[j].nd && cb->insts[j].r[0] == r)
          last = false;
      MInst c = m;
      if (!(fits && copy32(c)) && !w32(c, last))
        return;
      any |= c.aux != m.aux || c.op != m.op;
    }
    if (!any)
      return;
    for (u32 k = from; k < n; k++) {
      MInst& m = cb->insts[k];
      if ((m.flags & MF_DBG) || !m.nd || m.r[0] != r)
        continue;
      bool last = true;
      for (u32 j = k + 1; j < n; j++)
        if (cb->insts[j].nd && cb->insts[j].r[0] == r)
          last = false;
      // a copy before a two-address operation (its low half is enough), or
      // of a value that fits
      if (!((fits || !last) && copy32(m)))
        w32(m, last);
    }
  }

  // the 32-bit extension that is the only user of i, if i has a 32-bit form
  Inst* fuse32(Inst* i) {
    if (ext32() == Op::Const || M.wordBits != 64 || i->ty != IT_W)
      return nullptr;
    switch (i->op) {
    case Op::Add:
    case Op::Sub:
    case Op::Mul:
    case Op::Neg:
    case Op::Not:
    case Op::And:
    case Op::Or:
    case Op::Xor:
    case Op::Select:
      break;
    // a 32-bit shift takes its count modulo 32
    case Op::Shl:
      if (isC(i->args[1]) && (u64)i->args[1]->imm < 32)
        break;
      return nullptr;
    // divisions of the low 32 bits (FT_DIV32)
    case Op::DivS:
    case Op::DivU:
    case Op::RemS:
    case Op::RemU:
      if (i->imm == 32)
        break;
      return nullptr;
    default: return nullptr;
    }
    Inst* x = nullptr;
    for (Inst* u : i->users) {
      if (u->op == Op::DbgValue)
        continue;
      if (x)
        return nullptr;
      x = u;
    }
    return x && x->op == ext32() && x->imm == 32 && x->bb == i->bb ? x : nullptr;
  }

  // --- memory operands: a load whose one user is selected as an
  // instruction reading memory itself becomes that operand (add r, [m]),
  // a load, an operation of it and its store to the same address become
  // one read-modify-write instruction (add [m], r); no write that may
  // alias may lie between them in the emitted order. The load folding of
  // tree pattern selection (Aho, Ganapathi and Tjiang, TOPLAS 11(4), 1989),
  // as LLVM's SelectionDAGISel::IsLegalToFold and X86DAGToDAGISel::
  // foldLoadStoreIntoMemOperand decide it. ---
  // whether u's instruction reads its operand l from memory (target forms)
  virtual bool memSource(Inst* u, Inst* l) { return false; }
  // whether store s of u, an operation of l loaded from s's address, is one
  // instruction updating memory: by default a word operation in the
  // target's table of forms (rmw, nrmw)
  const RmwForm* rmw = nullptr;
  u32 nrmw = 0;
  const RmwForm* rmwOf(Op op) {
    for (u32 k = 0; k < nrmw; k++)
      if (rmw[k].op == op)
        return &rmw[k];
    return nullptr;
  }
  virtual bool memUpdate(Inst* s, Inst* u, Inst* l) {
    const RmwForm* r = l->ty == IT_W && u->ty == IT_W ? rmwOf(u->op) : nullptr;
    return r && (r->commut || u->args[0] == l);
  }
  // of a store updating memory with u: the load and the other operand
  Inst* rmwLoad(Inst* u) { return folded[u->args[0]->id] == F_RMW ? u->args[0] : u->args[1]; }
  Inst* rmwOperand(Inst* u) { return folded[u->args[0]->id] == F_RMW ? u->args[1] : u->args[0]; }
  // its instruction, the immediate form (the operand in aux) or the register one
  MInst rmwInst(Inst* s, Inst* u, bool imm) {
    const RmwForm* r = rmwOf(u->op);
    MInst m;
    m.op = imm ? r->mi : r->mr;
    m.msize = s->size;
    if (imm)
      m.aux = (u32)rmwOperand(u)->imm;
    return m;
  }
  // --- vector lane operations from the target's table of forms (vec,
  // nvec), the first row of the operation and lane type; the target puts
  // the instruction (vecPut: its lane fields, a two-address copy) and
  // selects what has no row itself ---
  const VecForm* vec = nullptr;
  u32 nvec = 0;
  const VecForm* vecOf(Op op, u8 ty) {
    if (!isVecTy(ty))
      return nullptr;
    for (u32 k = 0; k < nvec; k++)
      if (vec[k].op == op && (vec[k].lanes >> (ty - IT_V8) & 1))
        return &vec[k];
    return nullptr;
  }
  virtual void vecPut(MInst m, const VecForm& f, Inst* i) { put(m); }
  virtual u32 vecZero() { fatal("internal: no vector zero"); }
  bool vecForm(Inst* i) {
    const VecForm* f = vecOf(i->op, i->ty);
    if (!f)
      return false;
    MInst m;
    m.op = f->mop;
    m.nd = 1;
    m.nu = 1;
    m.imm = f->imm;
    m.r[1] = v(i->args[0]);
    switch (f->shape) {
    case VS_BIN:
      m.nu = 2;
      m.r[2] = v(i->args[1]);
      break;
    case VS_REV:
      m.nu = 2;
      m.r[2] = m.r[1];
      m.r[1] = v(i->args[1]);
      break;
    case VS_SELF:
      m.nu = 2;
      m.r[2] = m.r[1];
      break;
    case VS_NEG:
      m.nu = 2;
      m.r[2] = m.r[1];
      m.r[1] = vecZero();
      break;
    case VS_SHIFT:
    case VS_ROTL:
    case VS_ROTR: {
      u32 bits = 8 * laneBytes(i->ty), c = (u32)i->args[1]->imm & (bits - 1);
      if (f->shape != VS_SHIFT && (f->shape == VS_ROTL) != (i->op == Op::RotL))
        c = (bits - c) & (bits - 1);
      m.imm |= c;
      break;
    }
    default: break;
    }
    m.r[0] = v(i);
    vecPut(m, *f, i);
    return true;
  }

  bool memLoad(Inst* x) { return folded[x->id] == F_MEM; }
  Vec<u32> at;      // by instruction: its place in its block
  Vec<u8> slotEsc;  // by slot: its address escapes (computed when needed)
  bool privateObj(Inst* o) {
    if (o->op == Op::Global)
      return o->imm < M.escapes.n && !M.escapes[(u32)o->imm];
    if (!slotEsc.n) {
      slotEsc.resize(f.slots.n + 1);
      slotEsc.fill(0);
      for (Block* b : f.blocks)
        for (Inst* i : b->insts)
          if (!i->dead && i->op == Op::Slot && addressEscapes(i))
            slotEsc[(u32)i->imm] = 1;
    }
    return !slotEsc[(u32)o->imm];
  }
  // w leaves what l reads alone (a call writes globals by name and
  // escaping slots; volatile accesses order memory others may reach)
  bool keeps(Inst* w, Inst* l) {
    Inst* o = addrObject(l->args[0]);
    bool calm = readOnlyObject(M, o) || (o && o->op == Op::Slot && privateObj(o));
    switch (w->op) {
    case Op::Call:
    case Op::CallInd:
    case Op::Syscall: return calm;
    case Op::Load:
    case Op::VLoad: return !w->vol || calm || (o && privateObj(o));
    case Op::Store:
    case Op::VStore:
      if (w->vol && !calm && !(o && privateObj(o)))
        return false;
      return !mayAlias(M, w->args[0], w->op == Op::Store ? w->size : 0, l->args[0], l->size,
                       [&](Inst* x) { return privateObj(x); });
    default: return true;
    }
  }
  // no write from l to place e of its block changes what l reads; the
  // search is bounded like the optimizer's (debug markers not counted)
  bool unchanged(Inst* l, u32 e) {
    const u32 BUDGET = 256;
    u32 n = 0;
    for (u32 p = at[l->id] + 1; p < e; p++) {
      Inst* w = l->bb->insts[p];
      if (w->op == Op::DbgValue)
        continue;
      if (++n > BUDGET || !keeps(w, l))
        return false;
    }
    return true;
  }
  // a sum some address takes apart (a memory access at it, or plus a
  // constant), so its operands are read beside its instruction
  static bool takenApart(Inst* u) {
    if (u->op != Op::Add)
      return false;
    for (Inst* w : u->users) {
      bool mem = w->op == Op::Load || w->op == Op::VLoad || w->op == Op::Store || w->op == Op::VStore || w->op == Op::Prefetch;
      if ((mem && w->args[0] == u) || (w->op == Op::Add && isC(w->args[1]) && w->args[0] == u))
        return true;
    }
    return false;
  }
  // a non-volatile load of block b with one user (debug markers aside)
  static bool single(Inst* l, Block* b) {
    return l->op == Op::Load && !l->vol && !l->dead && l->bb == b && realUsers(l) == 1;
  }
  // x is materialized for u (a constant or an address) or u is its only
  // use, in u's block: the two-address form of u needs no copy of x. Where
  // a selection otherwise takes the dying operand as destination or a
  // three-address form (float sums and products, lea), it folds no load:
  // copy and memory form are no shorter (and slower on Zen 5 before a
  // further folded operation)
  static bool dies(Inst* x, Inst* u) {
    return x->op == Op::Const || x->op == Op::Slot || x->op == Op::Global || x->op == Op::Func ||
           (x->bb == u->bb && realUsers(x) == 1);
  }
  // an operation that computes a condition of its operands itself (foldsUse)
  bool condUser(Inst* u) {
    for (Inst* a : u->args)
      if (a->id < folded.n && folded[a->id] == F_COND && u->op != Op::CondBr && u->op != Op::Select)
        return true;
    return false;
  }
  void memOperands(Block* b) {
    if (!M.level)
      return;
    for (u32 k = 0; k < b->insts.n; k++)
      at[b->insts[k]->id] = k;
    // store s of u = l op x (or x op l), l loaded from s's address
    for (Inst* s : b->insts) {
      if (s->op != Op::Store || s->vol)
        continue;
      Inst* u = s->args[1];
      if (u->bb != b || folded[u->id] || bitIdx[u->id] || realUsers(u) != 1 || takenApart(u) || condUser(u))
        continue;
      for (Inst* l : u->args)
        if (single(l, b) && l->args[0] == s->args[0] && l->size == s->size && memUpdate(s, u, l) && unchanged(l, at[s->id])) {
          folded[l->id] = folded[u->id] = F_RMW;
          break;
        }
    }
    // a load its user reads from memory, one per instruction: at its
    // user's place, or a compare's branch or select that computes it
    for (Inst* l : b->insts) {
      if (!single(l, b) || folded[l->id])
        continue;
      Inst* u = realUser(l);
      if (u->bb != b || u->op == Op::Phi || folded[u->id] >= F_EXT32 || bitIdx[u->id] || takenApart(u) || condUser(u))
        continue;
      bool other = false;
      for (Inst* a : u->args)
        other |= memLoad(a);
      Inst* e = u;
      if (folded[u->id] == F_COND) {
        if (realUsers(u) != 1)
          continue;
        e = realUser(u);
      }
      if (!other && memSource(u, l) && unchanged(l, at[e->id]))
        folded[l->id] = F_MEM;
    }
  }

  // the negations FMA of type ty takes in one instruction (fmsub, fnmadd,
  // fnmsub): bit 0 of the product, bit 1 of the addend
  virtual u32 fmaNegs(u8 ty) { return 0; }
  // whether a negation of FMA's result is one instruction with it (MIPS nmadd)
  virtual bool fmaNegSum(u8 ty) { return false; }
  void fmaOperands(Block* b) {
    if (!M.level)
      return;
    for (Inst* i : b->insts) {
      u32 n = i->dead || i->op != Op::FMA ? 0 : fmaNegs(i->ty);
      for (u32 k = 0; n && k < 3; k++) {
        Inst* a = i->args[k];
        if (a->op == Op::FNeg && a->bb == b && realUsers(a) == 1 && (n >> (k / 2) & 1))
          folded[a->id] = F_NEG;
      }
    }
    // an FMA only its negation uses: F_NEG, computed by the negation
    for (Inst* i : b->insts) {
      Inst* a = i->dead || i->op != Op::FNeg || folded[i->id] ? nullptr : i->args[0];
      if (a && a->op == Op::FMA && a->bb == b && realUsers(a) == 1 && fmaNegSum(a->ty))
        folded[a->id] = F_NEG;
    }
  }
  // whether the logical operations take an inverted operand (and with
  // complement, or with complement, equivalence) or invert their result
  virtual bool notForms() { return false; }
  static bool logical(Inst* x) { return (x->op == Op::And || x->op == Op::Or || x->op == Op::Xor) && x->ty == IT_W; }
  static Inst* otherOf(Inst* u, Inst* x) { return u->args[0] == x ? u->args[1] : u->args[0]; }
  // a not its logical users take (F_NOT), else the logical operation it inverts (F_NOT)
  void notOperands(Block* b) {
    if (!M.level || !notForms())
      return;
    for (Inst* i : b->insts) {
      if (i->dead || i->op != Op::Not || i->ty != IT_W || folded[i->id])
        continue;
      bool all = realUsers(i) > 0;
      for (Inst* u : i->users)
        if (!u->dead && u->op != Op::DbgValue) {
          Inst* o = otherOf(u, i);
          all &= u->bb == b && logical(u) && !folded[u->id] && o != i && !isC(o) && o->op != Op::Not;
        }
      Inst* a = i->args[0];
      if (all)
        folded[i->id] = F_NOT;
      else if (logical(a) && a->bb == b && realUsers(a) == 1 && !folded[a->id] && !isC(a->args[0]) && !isC(a->args[1]))
        folded[a->id] = F_NOT;
    }
  }
  // operand k of FMA i, without a negation it takes (flipped in neg)
  Inst* fmaArg(Inst* i, u32 k, u32& neg) {
    Inst* a = i->args[k];
    if (folded[a->id] != F_NEG)
      return a;
    neg ^= k / 2 + 1;
    return a->args[0];
  }

  // Sibling calls (-O1; GCC's sibcall, LLVM's tail calls): a direct call
  // whose result the function returns right after it jumps to its callee
  // after the epilogue, where the callee takes its arguments in registers
  // and a stack argument area (o32's home of a0-a3) no larger than the
  // function's own, returns in the same registers, and no address of the frame escapes
  // (nothing the callee may reach dies with it); not a call that never
  // returns (throw), whose caller stays in backtraces. Targets take one by
  // tailOk and tailCall: the argument copies and the jump, which ends the block;
  // with tailStack also stack arguments, stored into the function's own
  // incoming ones (all argument values in registers first)
  virtual bool tailOk(Inst* call) { return false; }
  virtual bool tailStack() { return false; }
  virtual void tailCall(Inst* call) {}
  bool frameEscapes = false;
  static bool sameLoc(const ArgLoc& a, const ArgLoc& b) {
    return a.stack == b.stack && a.fp == b.fp && a.single == b.single && a.ptr == b.ptr && a.byte == b.byte && a.reg == b.reg &&
           a.off == b.off;
  }
  // x reaches memory only as the address of its own accesses
  static bool escapes(Inst* x) {
    for (Inst* u : x->users) {
      if (u->dead || u->op == Op::DbgValue)
        continue;
      bool mem = u->op == Op::Load || u->op == Op::VLoad || u->op == Op::Prefetch || u->op == Op::Store || u->op == Op::VStore;
      if (mem && u->args[0] == x && !(u->args.n > 1 && u->args[1] == x))
        continue;
      if ((u->op == Op::Add || u->op == Op::Sub) && u->args[0] == x && isC(u->args[1]) && !escapes(u))
        continue;
      return true;
    }
    return false;
  }
  // the call in tail position b ends with, if a sibling call
  // (or one branching to a block that only returns, the call's result
  // through a phi: the returns merged, as inlining leaves them)
  Inst* sibling(Block* b) {
    Inst* t = b->term();
    if (!M.level || frameEscapes || !t)
      return nullptr;
    Inst *ret = t, *val = t->args.n ? t->args[0] : nullptr;
    if (t->op == Op::Br) {
      Block* r = t->tgt[0];
      ret = r->term();
      if (!ret || ret->op != Op::Ret)
        return nullptr;
      val = ret->args.n ? ret->args[0] : nullptr;
      for (Inst* i : r->insts)
        if (!i->dead && i != ret && i->op != Op::DbgValue && (i != val || i->op != Op::Phi))
          return nullptr;
      if (val && val->bb == r)
        for (u32 k = 0; k < r->preds.n; k++)
          if (r->preds[k] == b)
            val = val->args[k];
    }
    if (ret->op != Op::Ret || ret->imm == RET_NEVER)
      return nullptr;
    Inst* c = nullptr;
    for (u32 k = b->insts.n - 1; k-- > 0 && !c;)
      if (!b->insts[k]->dead && b->insts[k]->op != Op::DbgValue)
        c = b->insts[k];
    if (!c || c->op != Op::Call)
      return nullptr;
    const CallSig& g = callSig(c);
    bool res = (!val && c->ty == IT_VOID) ||
               (val == c && ret->args.n == 1 && g.rets.n == 1 && f.abi.rets.n == 1 && sameLoc(g.rets[0], f.abi.rets[0]));
    for (const ArgLoc& l : g.locs)
      res &= !l.stack || tailStack();
    return res && g.argStack <= f.abi.argStack && !g.pop && !f.abi.pop && tailOk(c) ? c : nullptr;
  }

  virtual void entry() = 0;                   // start of the entry block
  virtual void copyTo(u32 dst, Inst* a) = 0;  // dst = value of a
  virtual void inst(Inst* i) = 0;             // includes terminators
  // a condition its branch computes itself (compares; targets add theirs)
  virtual bool foldsBranch(Inst* c) { return isCmp(c->op); }
  // a condition its select computes itself (targets with select instructions)
  virtual bool foldsSelect(Inst*) { return false; }
  // a condition that user u (an add, subtract or negation of its 0/1
  // value) computes itself: adc/sbb on x86, cinc/csetm on AArch64
  virtual bool foldsUse(Inst* c, Inst* u) { return false; }
  // marks the parts of conditions the target computes in one (F_PART)
  virtual void prepare(Block*) {}
  // an And the target tests against 0 in its compare (x86 test, AArch64 tst)
  virtual bool testsAnd(Inst* a) { return false; }
  // of == or != 0 of an And used only there: the And (F_AND), else null
  Inst* tested(Inst* c) {
    if ((c->op != Op::Eq && c->op != Op::Ne) || c->args[0]->ty != IT_W)
      return nullptr;
    Inst *a = c->args[0], *z = c->args[1];
    if (isC(a))
      std::swap(a, z);
    if (!isC(z) || z->imm || a->op != Op::And || a->bb != c->bb || realUsers(a) != 1 || (a->id < folded.n && folded[a->id] && folded[a->id] != F_AND))
      return nullptr;
    return a;
  }
  static u32 realUsers(Inst* x) {
    u32 n = 0;
    for (Inst* u : x->users)
      n += u->op != Op::DbgValue;
    return n;
  }
  // a condition of its block that each of its selects and its branch
  // compute again themselves
  bool foldable(Inst* c, Block* b) {
    if (c->bb != b)
      return false;
    for (Inst* u : c->users) {
      if (u->op == Op::DbgValue)
        continue;
      if (u->bb != b)
        return false;
      bool sel = u->op == Op::Select && u->args[1] != c && u->args[2] != c;
      if (u->op == Op::CondBr ? !foldsBranch(c) : sel ? !foldsSelect(c)
                                                      : !foldsUse(c, u))
        return false;
    }
    return true;
  }
  // the first user that is not a debug marker
  static Inst* realUser(Inst* x) {
    for (Inst* u : x->users)
      if (u->op != Op::DbgValue)
        return u;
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
      for (u32 k = 0; k < si; k++)
        dup |= b->succs[k] == s;
      if (dup)
        continue;
      u32 pi = 0;
      while (s->preds[pi] != b)
        pi++;
      for (Inst* p : s->insts) {
        if (p->op != Op::Phi)
          break;
        u32 from = cb->insts.n;
        copyTo(tmp(p), p->args[pi]);
        // a phi of values that fit in 32 bits takes them by 32-bit copies
        if (short32() && p->ty == IT_W && p->zeroAbove && p->zeroAbove <= 32)
          for (u32 k = from; k < cb->insts.n; k++)
            if (cb->insts[k].nd && cb->insts[k].r[0] == ptmp[p->id])
              copy32(cb->insts[k]);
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
    // a condition folded into its branch, a load or operation folded into
    // memory operands have no register, a value of more than two words (64
    // bits on 16-bit targets) no location yet: unavailable
    if (i->args.n > DBG_PIECES) {
      m.aux = 0;
      put(m);
      return;
    }
    for (Inst* a : i->args)
      if (folded[a->id] == F_COND || folded[a->id] >= F_MEM) {
        m.aux = 0;
        put(m);
        return;
      }
    for (u32 k = 0; k < i->args.n; k++) {
      Inst* a = i->args[k];
      u32 kind = DK_REG;
      i64 val = 0;
      if (a->op == Op::Const) {
        kind = isFloatTy(a->ty) ? DK_FCONST : DK_CONST;
        val = a->imm;
      } else if (a->op == Op::Slot) {
        kind = DK_SLOTADDR;
        val = a->imm;
      } else if (a->op == Op::Global) {
        kind = DK_GLOBAL;
        val = a->imm;
      } else if (a->op == Op::Func) {
        kind = DK_FUNC;
        val = a->imm;
      } else
        m.r[k] = PENDING | a->id;  // resolved after selection: no vreg numbering of its own
      setDbgKind(m, k, kind);
      if (k == 0)
        m.imm = val;
      else
        m.coff = (i32)val;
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
      if (b->term() && b->term()->op == Op::JumpTable)
        tables[b->id] = nb++;
    mf.blocks.resize(nb);
    for (Slot& s : f.slots)
      mf.slots.push(MSlot{s.size, s.align, 0});
    vr.resize(f.nextId);
    ptmp.resize(f.nextId);
    folded.resize(f.nextId);
    at.resize(f.nextId);
    updStep.resize(f.nextId);
    insAt.resize(f.nextId);
    bitIdx.resize(f.nextId);
    if (foldsData) {
      gMark.resize(M.globals.n);
      gMark.fill(0);
      gCost.resize(M.globals.n);
      gReg.resize(M.globals.n);
    }
    for (Block* b : f.blocks)
      for (Inst* i : b->insts)
        frameEscapes |= !i->dead && i->op == Op::Slot && escapes(i);
    Vec<u8> tailEnd;
    tailEnd.resize(f.blocks.n);
    tailEnd.fill(0);
    for (Block* b : f.blocks) {
      cb = &mf.blocks[b->id];
      flagsCond = nullptr;
      Inst* tail = sibling(b);
      if (tail)
        tailEnd[b->id] = 1;
      if (b->id == 0) {
        line = mf.line;
        file = mf.file;
        site = 0;
        entry();
      }
      prepare(b);
      for (Inst* i : b->insts)
        if (Inst* a = i->dead ? nullptr : tested(i))
          if (testsAnd(a))
            folded[a->id] = F_AND;
      Inst* t = b->term();
      if (t && t->op == Op::CondBr && foldable(t->args[0], b))
        folded[t->args[0]->id] = 1;
      for (Inst* i : b->insts) {
        if (!i->dead && i->op == Op::Select && foldable(i->args[0], b))
          folded[i->args[0]->id] = 1;
        for (Inst* c : i->args)
          if (!i->dead && i->op != Op::Select && i->op != Op::CondBr && !condUser(i) && foldsUse(c, i) && foldable(c, b))
            folded[c->id] = 1;
      }
      fmaOperands(b);
      notOperands(b);
      singleBits(b);
      memOperands(b);
      updates(b);
      insertions(b);
      for (u32 k = 0; k < b->insts.n; k++) {
        Inst* i = b->insts[k];
        if (foldsData && (!k || isCall(b->insts[k - 1])))
          dataStretch(b, k);
        line = i->loc.line;
        file = i->loc.file;
        site = i->loc.site;
        if (i == t)
          phiCopies(b);
        if (i->op == Op::DbgValue) {
          dbg(i);
          continue;
        }
        if (i == tail) {
          tailCall(i);
          break;
        }
        if (folded[i->id] >= F_EXT32)
          continue;  // computed by its operand's 32-bit form, or its user
        // i defines the extension's vreg; if a 32-bit form is missing, the
        // extension still runs on that vreg
        if (Inst* x = fuse32(i)) {
          vr[i->id] = v(x);
          u32 from = cb->insts.n;
          inst(i);
          bool ok = true;
          for (u32 mi = from; mi < cb->insts.n; mi++) {
            MInst& m = cb->insts[mi];
            bool last = true;
            for (u32 j = mi + 1; j < cb->insts.n; j++)
              if (cb->insts[j].nd && cb->insts[j].r[0] == vr[i->id])
                last = false;
            if (m.nd && m.r[0] == vr[i->id] && !w32(m, last))
              ok = false;
          }
          if (ok)
            folded[x->id] = 2;
          continue;
        }
        u32 from = cb->insts.n;
        inst(i);
        if (updStep.n && updStep[i->id])
          fatal("internal: an update form not taken");
        // 32-bit forms compute the low half from the operands' low halves
        // and clear the upper one: exact where only the low half is read,
        // or where the value fits in it
        bool fits = i->zeroAbove && i->zeroAbove <= 32;
        if (short32() && i->ty == IT_W && ((i->lowBits && i->lowBits <= 32) || fits))
          narrow32(i, from, fits);
        if (i->vol)
          for (u32 mi = from; mi < cb->insts.n; mi++)
            cb->insts[mi].flags |= MF_VOL;
      }
      // a sibling call ends the function
      for (Block* s : b->succs)
        if (!tail)
          cb->succs.push(s->id);
      if (b->weight.n == b->succs.n && !tail)
        for (double w : b->weight)
          cb->weight.push(w);
      cb->rem = b->rem;
    }
    // a return block that only sibling calls reached is left empty
    for (Block* r : f.blocks) {
      bool gone = r->preds.n > 0;
      for (Block* p : r->preds)
        gone &= tailEnd[p->id] != 0;
      if (gone) {
        mf.blocks[r->id].insts.clear();
        mf.blocks[r->id].succs.clear();
        mf.blocks[r->id].weight.clear();
      }
    }
    // a value that never got a vreg is unavailable
    for (MBlock& mb : mf.blocks)
      for (MInst& m : mb.insts) {
        if (!(m.flags & MF_DBG))
          continue;
        for (u32 k = 0; k < dbgPieces(m); k++)
          if (dbgKind(m, k) == DK_REG && (m.r[k] & PENDING)) {
            m.r[k] = vr[m.r[k] & ~PENDING];
            if (!m.r[k])
              setDbgKind(m, k, DK_NONE);
          }
      }
  }
};
