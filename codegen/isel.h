// rivr - target independent instruction selection driver
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/target.h"
#include "comp/abi.h"

// a target's loads and stores by size: 1, 2, 4, 8 bytes (loads zero and sign
// extending), floats of 2, 4, 8, 16
struct MemOps {
  u16 ld[2][4] = {}, st[4] = {}, fld[4] = {}, fst[4] = {};
  u16 load(const Inst* i) const;
  u16 store(const Inst* i) const;
};

// C++ leaves the order of a call's arguments open, and the code must not
// depend on it: v and reg return a value's register unassigned (LazyReg);
// it is assigned, and reg's constant or address materialized, where it
// converts to its number. The put helpers take their operands as VReg, a
// register or such a value, and convert them last first.
struct ISel;
struct LazyReg {
  ISel* s;
  Inst* i;
  bool mat;
  LazyReg(ISel* s, Inst* i, bool mat) : s(s), i(i), mat(mat) {}
  LazyReg(const LazyReg&) = delete;
  inline operator u32() &&;
};
// one word: a register's number, or an unassigned value (its Inst, bit 1 for reg's form)
struct VReg {
  u64 w;
  VReg(u32 r) : w((u64)r << 2) {}
  VReg(LazyReg&& l) : w((u64)(uintptr_t)l.i | 1 | (l.mat ? 2 : 0)) {}
  inline u32 get(ISel* s);
};

// Walks the SSA IR block by block. Phis become a copy from a per-phi
// temporary at block start; predecessors write the temporary before
// their terminator, which avoids the lost copy and swap problems.
struct ISel {
  IRModule& M;
  IRFunc& f;
  MFunc& mf;
  Vec<u32> vr;
  Vec<u8> folded;   // compares merged into their conditional branch
  Vec<u32> tables;  // by block: the block of its jump table's entries
  MBlock* cb = nullptr;

  // address() reads folded, also from a backend's analysis before run()
  ISel(IRModule& m, IRFunc& fn, MFunc& out);
  virtual ~ISel();

  // folded[] codes: 1 a condition its branch or selects compute, 2 a
  // result computed by another instruction (extension, update step,
  // product half), 3 a load its user reads from memory, 4 a load or
  // operation its store updates memory with, 5 a negation its fused
  // multiply-add takes (or a multiply-add its negation computes), 6 a bit
  // mask its compare with 0 tests, 7 a part of a condition its user
  // computes (prepare), 8 a not its logical user takes or a logical
  // operation its not inverts, 9 a mask, shift or extension its bit field
  // insertion takes, 10 a shift, not, mask or extension its single bit
  // operation takes, 11 a product, sum or difference its sum of products
  // takes
  enum : u8 { F_COND = 1,
              F_EXT32 = 2,
              F_MEM = 3,
              F_RMW = 4,
              F_NEG = 5,
              F_AND = 6,
              F_PART = 7,
              F_NOT = 8,
              F_INS = 9,
              F_BIT = 10,
              F_MAC = 11,
              F_RAL = 12,
              F_TAG = 13,     // a high-bit mask+tag compare folded to shr+cmp32
              F_TAGM = 14 };  // a multi-user/cross-block high-bit mask shifted once to shr+cmp32
  u32 newV(u8 cls = RC_INT) { return mf.newVreg(cls); }
  u32 cachedSlot(i32& slot, u32 size = 8, u32 align = 8) {
    if (slot < 0) {
      mf.slots.push(MSlot{size, align, 0});
      slot = (i32)mf.slots.n - 1;
    }
    return (u32)slot;
  }
  u32 line = 0;
  u32 file = 0;
  u32 site = 0;
  bool hasDbgPending = false;
  MInst& finish(MInst& m);
  MInst& put(const MInst& m);
  MInst& putP(u16 op);
  MInst& putI(u16 op, VReg d, VReg a, i64 imm = 0);
  MInst& putIA(u16 op, VReg d, VReg a, i64 imm, u32 aux);
  MInst& putR(u16 op, VReg d, VReg a, VReg b);
  MInst& putRA(u16 op, VReg d, VReg a, VReg b, u32 aux);
  MInst& putRI(u16 op, VReg d, VReg a, VReg b, i64 imm);
  MInst& putS(u16 op, VReg base, VReg val, i64 imm = 0);
  MInst& putSA(u16 op, VReg base, VReg val, i64 imm, u32 aux);
  MInst& putU(u16 op, VReg d, i64 imm);
  MInst& putR3(u16 op, VReg d, VReg a, VReg b, VReg c);
  MInst& putFrame(u16 op, u32 d, u32 base, u32 slot, i64 imm = 0);
  MInst& putSym(u16 op, u32 d, u32 sym);
  MInst& putBr(u16 op, u32 sym);
  MInst& putBr1(u16 op, u32 a, u32 sym);
  MInst& putBr2(u16 op, VReg a, VReg b, u32 sym);
  MInst& put2(u16 op, VReg d, VReg b);
  MInst& put2A(u16 op, VReg d, VReg b, u32 aux);
  MInst& put2i(u16 op, u32 d, i64 imm);
  MInst& putLd(u16 op, VReg d, VReg base, i64 disp = 0) { return putI(op, d, base, disp); }
  MInst& putSt(u16 op, VReg base, VReg val, i64 disp = 0) { return putS(op, base, val, disp); }
  MInst& putRR(u16 op, VReg d, VReg s) { return putI(op, d, s, 0); }

  // Condition flags shared by the users of one compare: flagsCond's
  // compare set them (true where condition flagsCc holds) and no
  // instruction since wrote them. A target opts in with Target::flagsRes,
  // the flags resource its schedInfo reports (so scheduling and the
  // allocation's rewrites see them), and its selection setting tgt and
  // asking flagsHold before a compare, flagsSet after.
  Target* tgt = nullptr;
  Inst* flagsCond = nullptr;
  u8 flagsCc = 0;
  u32 flagsIdx = ~0u;
  bool writesFlags(const MInst& m);
  bool flagsHold(Inst* c, u8& cc);
  void flagsSet(Inst* c, u8 cc);
  // the register class of a value; vectors in RC_VEC unless the target
  // keeps them in its integer or float registers (IA-64)
  virtual u8 cls(Inst* i) { return isVecTy(i->ty) ? RC_VEC : isFloatTy(i->ty) ? RC_FP
                                                                              : RC_INT; }
  u32 vNow(Inst* i);
  [[nodiscard]] LazyReg v(Inst* i) { return LazyReg(this, i, false); }
  Inst* physTmp = nullptr;
  u32 physReg = 0;
  virtual void selectAsm(Inst* i);
  // the calling convention's location of a parameter word (comp/abi.cc)
  const ArgLoc& paramLoc(Inst* arg) { return f.abi.locs[f.abi.locFirst[(u32)arg->imm] + (arg->aux ? arg->aux - 1 : 0)]; }
  // the signature of a direct or indirect (target args[0]) call
  const CallSig& callSig(Inst* call) { return call->op == Op::CallInd ? M.sigs[(u32)call->imm] : M.funcs[(u32)call->imm]->abi; }
  static bool isC(Inst* i) { return i->op == Op::Const; }
  static bool isK0(Inst* i) { return isC(i) && !isFloatTy(i->ty) && !i->imm; }
  // n for a word constant of n low ones (2^n - 1), else 0
  static u32 maskWidthOf(Inst* c) { return isC(c) && c->ty == IT_W ? maskWidth((u64)c->imm) : 0; }
  // the AddC or SubC reading the carry of s, right after it (comp/expand.cc)
  static Inst* carryUser(Inst* s);
  Vec<Inst*> products;
  void pairProducts(Block* b);
  Inst* productMate(Inst* i) { return products.n ? products[i->id] : nullptr; }

  // --- addresses: base (a value or a stack slot) + (index << shift) + disp ---
  struct Addr {
    Inst* base = nullptr;
    i32 slot = -1;
    Inst* index = nullptr;
    u32 shift = 0;
    i64 disp = 0;
    bool far = false;  // the index may be the distance to another object (MF_FAR)
  };

  // what the target's loads and stores of size bytes take: index shifts
  // (bit s for index << s, 0 for no indexed mode), whether a displacement
  // or a stack slot base goes with an index, and which displacements fit
  virtual u32 indexShifts(u32 size) { return M.addr.shiftsOf(size); }
  bool indexDisp() const { return M.addr.indexDisp; }
  virtual bool dispOk(i64 d) { return true; }

  // x only feeds addresses: additions, shifts that only do, and memory
  // accesses at x (debug markers aside); else x is computed anyway, and
  // folding its constant into a displacement would keep its operand live
  bool onlyAddresses(Inst* x);
  // whether an access may take the constant of the sum x as its displacement, and x's other operand as its base
  bool addressed(Inst* x);
  // constant terms of an add chain go to d while they fit; below the top
  // (the value an address or lea computes) only of sums nothing else needs
  Inst* peel(Inst* a, i64& d, bool top = false);
  enum : u8 { A_SEEN = 1,
              A_STEP = 2,
              A_CROSS = 4,
              A_ONLY_SEEN = 8,
              A_ONLY = 16 };
  Vec<u8> addrUse;
  Vec<u8> blkVisited;
  Vec<Inst*> constAnchor;  // by Const id: nearby large address constant anchor
  void initConstAnchors();
  u8 addrUses(Inst* a);
  // the address a as the target can encode it, for an access of size bytes
  // an instruction a user absorbs (AArch64 madd), without a register of
  // its own, so no address takes it as the index
  virtual bool absorbed(Inst*) { return false; }
  Addr address(Inst* a, u32 size, bool self = false);
  // fill base/index/disp/flags/sym of m from r; returns true when MF_DATA folded
  bool placeAddr(const Addr& r, MInst& m, u32 bi, u32 size, u32 dataBase = 0, bool allowData = false);

  // --- update forms (pre- and post-indexed accesses): an
  // access at p computes the step u = p + c of its block that is computed
  // anyway: post, the last access at p before u; pre, an access at u as
  // its first use; the step c a constant, or a register s (u = p + s).
  // M.addr has the target's forms, updateOk refines them ---
  struct Update {
    Inst *u = nullptr, *p = nullptr, *s = nullptr;
    i64 c = 0;
    bool pre = false;
  };
  virtual bool updateOk(Inst* m, Inst* u, i64 c, bool pre);
  // u = p + step, the step a constant or a register other than p from another block
  bool stepAdd(Inst* u);
  static i64 stepC(Inst* u) { return isC(u->args[1]) ? u->args[1]->imm : 0; }
  // a field of x that one extract (ubfx, sbfx, ext) takes, lsb + width <=
  // bits: (x >> s) & (2^w - 1), zext or sext of x >> s, (x << l) >> r
  static bool bitField(Inst* i, u32 bits, Inst*& x, u32& lsb, u32& width, bool& sgn);
  // funnel shift right: (lo >> k) | (hi << (W - k)), 1 <= k < W
  bool matchFunnelShift(Inst* i, Inst*& hi, Inst*& lo, u32& k, bool& w32);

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
  virtual bool hasInsert() { return false; }
  virtual bool insertOk(const Insert&) { return false; }
  // not a condition its user computes or an operand it reads from memory
  bool inReg(Inst* x) { return !folded[x->id] || folded[x->id] == F_EXT32; }
  // a source candidate: b's bits at V are those of y shifted left by sh
  struct InsSrc {
    Inst* y;
    u64 V;
    i32 sh;
  };
  // the sources of b from the outermost to the deepest, V starting as its
  // bits that may be set
  Vec<InsSrc> insSrc;
  void insSources(Inst* b, u64 V, Vec<InsSrc>& out);
  // a and u have the same bits at m
  static bool sameAt(Inst* a, Inst* u, u64 m);
  // zero bits of x's register: above those its users read it holds anything (a 32-bit form, an insertion)
  u64 regZeroBits(Inst* x);
  bool bitInsert(Inst* i, Insert& r);
  // the insertions of block b, decided before its selection: the operations
  // between them and x or y that only they read are not computed (F_INS)
  Vec<Insert> ins;
  Vec<u32> insAt;  // by instruction: 1 + its insertion in ins
  void absorb(Inst* n, Inst* i, const Insert& r);
  void release(Inst* n);
  void insertions(Block* b);
  const Insert* insertAt(Inst* i) { return insAt.n && insAt[i->id] ? &ins[insAt[i->id] - 1] : nullptr; }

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
  virtual bool hasBit() { return false; }
  virtual bool bitOk(Inst* i, const Bit&) { return false; }
  // n without the extensions and masks that keep the bits of a word's bit number
  Inst* bitNum(Inst* n);
  // b = 1 << n (~(1 << n) with inv), perhaps extended from w bits: n, else null
  static Inst* oneShl(Inst* b, bool inv, u32& w, bool& sgn);
  // the lowest set bit operations
  bool lowBit(Inst* i, Inst* x, Inst* b, bool c32, Bit& r);
  bool singleBit(Inst* i, Bit& r);
  // the single bit operations of block b, decided before its selection
  Vec<Bit> bits;
  Vec<u32> bitIdx;  // by instruction: 1 + its operation in bits
  void absorbBit(Inst* p, Inst* i, const Bit& r);
  void singleBits(Block* b);
  const Bit* bitAt(Inst* i) { return bitIdx.n && bitIdx[i->id] ? &bits[bitIdx[i->id] - 1] : nullptr; }
  static bool fixedAddr(Inst* p) { return p->op == Op::Const || p->op == Op::Slot || p->op == Op::Global || p->op == Op::Func; }
  // an upper bound of the unsigned lanes of integer vector x: narrower
  // elements zero-extended, constants, and sums, differences and products of them
  u64 laneMax(Inst* x, u32 depth = 6);
  static bool uses(Inst* x, Inst* v);
  void indexSteps(Block* b);
  Update findUpdate(Inst* m);
  // the forms of a block, decided before its selection (a pre-update
  // access computes a step that comes before it): by access, the step
  Vec<Inst*> updStep;
  Vec<u32> predAt;                             // predOf by block
  Vec<Inst*> lastAccess, firstUse, lastUse;    // by id: of the block being indexed
  Vec<Inst*> stepAhead;                        // by id: the step before any access at its operand
  Vec<Inst*> accessSteps, nextStep, lastStep;  // by position: an access's steps as a list
  Vec<Inst*> earlyStep;                        // by position: an access's step ahead of it, unread until there
  void updates(Block* b);
  Update update(Inst* m);
  // the registers of an update form: the step's from a copy of p, defined
  // and read by the access (loads: value, step; stores: step, then the
  // value in r[2]), a register step the last use r[3]; the target encodes
  // r.c and r.pre
  void updateRegs(MInst& m, const Update& r, bool store);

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
  Vec<u8> inLoop;               // by block: inside a loop (populated by findLoops)
  void findLoops();
  bool curInLoop() const {
    u32 bi = (u32)(cb - &mf.blocks[0]);
    return bi < inLoop.n && inLoop[bi] != 0;
  }
  u32 stretch = 0;
  // constant terms down to a global, taken whole
  Inst* peelData(Inst* a, i64& d, bool top);
  bool shared(Inst* g) {
    u32 k = (u32)g->imm;
    return gMark[k] == stretch && gCost[k] > 2;
  }
  // an access of g plus d costs no more than one from a register (gp's window)
  virtual bool dataShort(Inst* g, i64 d) { return false; }
  // the address of another object's or library's symbol: Mach-O's linker
  // takes it only from the GOT
  bool machoGot(Inst* i) const {
    return tgt && tgt->macho && tgt->object &&
           (i->op == Op::Global ? M.globals[(u32)i->imm].undef || M.globals[(u32)i->imm].sect == Global::TLV : (u32)i->imm != FUNC_HERE && M.funcs[(u32)i->imm]->imported);
  }
  bool dataFolded(Inst* g, i64 d, u32 size) {
    if (machoGot(g))
      return false;
    return !M.globals[(u32)g->imm].tls && dataFold(g, d, size) &&
           (!shared(g) || !dataNear(d, size) || dataShort(g, d));
  }
  // the register of g's address shared in this stretch (0: none yet), its definition
  u32 dataReg(Inst* g) { return foldsData && g->op == Op::Global && shared(g) ? gReg[(u32)g->imm] : 0; }
  void dataDef(Inst* g, u32 r) {
    if (foldsData && g->op == Op::Global && shared(g))
      gReg[(u32)g->imm] = r;
  }
  void dataUse(Inst* g, u32 c);
  static bool isCall(Inst* i) { return !i->dead && (i->op == Op::Call || i->op == Op::CallInd); }
  void dataCount(Inst* i);
  // the uses from instruction k of b on to its next call
  void dataStretch(Block* b, u32 k);

  // --- constant addresses (a device's registers): accesses near one another
  // share its register up to the next call, its low bits in the displacements ---
  static constexpr u32 ABS_BASES = 4;
  Inst absBase[ABS_BASES];
  u32 absReg[ABS_BASES], absN = 0;
  u32 absBlock = ~0u;  // where the registers are, ~0 outside of the selection
  RIVR_NOINLINE void absAddress(Addr& r, u32 size);
  // the register of a shared address (0: none yet), null for another constant
  u32* absRegOf(Inst* i) {
    for (u32 k = 0; k < absN; k++)
      if (i == &absBase[k])
        return &absReg[k];
    return nullptr;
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
  bool tryW32(u32 r, u32 from, bool fits, bool narrow);
  void narrow32(Inst* i, u32 from, bool fits);
  // the 32-bit extension that is the only user of i, if i has a 32-bit form
  Inst* fuse32(Inst* i);

  // --- memory operands: a load whose one user is selected as an
  // instruction reading memory itself becomes that operand (add r, [m]),
  // a load, an operation of it and its store to the same address become
  // one read-modify-write instruction (add [m], r); no write that may
  // alias may lie between them in the emitted order. The load folding of
  // tree pattern selection (Aho, Ganapathi and Tjiang, TOPLAS 11(4), 1989). ---
  virtual bool hasMemOps() { return false; }
  // whether RMW instructions set the zero flag for an immediately following branch
  virtual bool rmwFlags() { return false; }
  // whether u's instruction reads its operand l from memory (target forms)
  virtual bool memSource(Inst* u, Inst* l) { return false; }
  // whether store s of u, an operation of l loaded from s's address, is one
  // instruction updating memory: by default a word operation in the
  // target's table of forms (rmw, nrmw)
  const RmwForm* rmw = nullptr;
  u32 nrmw = 0;
  const RmwForm* rmwOf(Op op);
  bool memUpdate(Inst* s, Inst* u, Inst* l);
  // of a store updating memory with u: the load and the other operand
  Inst* rmwLoad(Inst* u) { return folded[u->args[0]->id] == F_RMW ? u->args[0] : u->args[1]; }
  Inst* rmwOperand(Inst* u) { return folded[u->args[0]->id] == F_RMW ? u->args[1] : u->args[0]; }
  // its instruction, the immediate form (the operand in aux) or the register one
  MInst rmwInst(Inst* s, Inst* u, bool imm);
  // --- vector lane operations from the target's table of forms (vec,
  // nvec), the first row of the operation and lane type; the target puts
  // the instruction (vecPut: its lane fields, a two-address copy) and
  // selects what has no row itself ---
  const VecForm* vec = nullptr;
  u32 nvec = 0;
  const VecForm* vecOf(Op op, u8 ty);
  virtual void vecPut(MInst& m, const VecForm& f, Inst* i) { put(m); }
  virtual void vecShiftBy(MInst& m, Inst* i) { fatal("internal: no vector shift by a register"); }  // by a splat
  virtual u32 vecZero() { fatal("internal: no vector zero"); }
  bool vecForm(Inst* i);

  bool memLoad(Inst* x) { return folded[x->id] == F_MEM; }
  Vec<u32> at;      // by instruction: its place in its block
  Vec<u8> slotEsc;  // by slot: its address escapes (computed when needed)
  bool privateObj(Inst* o);
  // w leaves what l reads alone (a call writes globals by name and
  // escaping slots; volatile accesses order memory others may reach)
  bool keeps(Inst* w, Inst* l);
  // no write from l to place e of its block changes what l reads; the
  // search is bounded like the optimizer's (debug markers not counted)
  bool unchanged(Inst* l, u32 e);
  // a sum some address takes apart (a memory access at it, or plus a
  // constant), so its operands are read beside its instruction
  static bool takenApart(Inst* u);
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
  bool condUser(Inst* u);
  void memOperands(Block* b);

  // the negations FMA of type ty takes in one instruction (fmsub, fnmadd,
  // fnmsub): bit 0 of the product, bit 1 of the addend
  virtual u32 fmaNegs(u8 ty) { return 0; }
  // whether a negation of FMA's result is one instruction with it (MIPS nmadd)
  virtual bool fmaNegSum(u8 ty) { return false; }
  void fmaOperands(Block* b);
  // whether the logical operations take an inverted operand (and with
  // complement, or with complement, equivalence) or invert their result
  virtual bool notForms() { return false; }
  static bool logical(Inst* x) { return (x->op == Op::And || x->op == Op::Or || x->op == Op::Xor) && x->ty == IT_W; }
  static Inst* otherOf(Inst* u, Inst* x) { return u->args[0] == x ? u->args[1] : u->args[0]; }
  // a not its logical users take (F_NOT), else the logical operation it inverts (F_NOT)
  void notOperands(Block* b);
  // operand k of FMA i, without a negation it takes (flipped in neg)
  Inst* fmaArg(Inst* i, u32 k, u32& neg);

  // Sibling calls (-O1): a direct call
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
  // a call through a pointer as one: the register its target waits in, a caller-saved
  // one that neither arguments nor the epilogue use (~0u: no such jump)
  virtual u32 tailReg() { return ~0u; }
  bool frameEscapes = false;
  static bool sameLoc(const ArgLoc& a, const ArgLoc& b);
  // the call in tail position b ends with, if a sibling call
  // (or one branching to a block that only returns, the call's result
  // through a phi: the returns merged, as inlining leaves them)
  Inst* sibling(Block* b);

  virtual void entry() = 0;  // start of the entry block
  // Op::RetAddr's value: d = the return address, read at the entry
  virtual void selRetAddr(u32 d) { selMov(d, tgt->ri.ra, IT_W); }
  u32 retAddr = 0;
  bool readsRA = false;
  // shared value materialization (reg/copyTo); backends set
  // the opcodes/regs below and override only the hooks they need
  // the address of data (a thread-local variable's is an offset or has its own code)
  bool isData(const Inst* i) const { return i->op == Op::Global && !M.globals[(u32)i->imm].tls; }
  u32 zeroReg = ~0u;
  u32 spReg = 0;
  u16 slotOp = 0, laOp = 0, lafOp = 0, tlsOp = 0;
  u8 addrCls = RC_INT;
  virtual u32 fconstReg(Inst*) { return ~0u; }
  virtual void selImm(u32 d, i64 val) { fatal("internal: no selImm"); }
  virtual void selFConst(u32 d, Inst* i) { fatal("internal: no selFConst"); }
  virtual u32 selSlot(u32 slot);
  virtual void selLa(u32 d, Inst* i);
  virtual u32 selSym(Inst* i);
  virtual void selMov(u32 d, u32 s, u8 ty) { fatal("internal: no selMov"); }
  RIVR_NOINLINE u32 regNow(Inst* i);
  [[nodiscard]] LazyReg reg(Inst* i) { return LazyReg(this, i, true); }
  virtual void copyTo(u32 dst, Inst* a);  // dst = value of a
  virtual void inst(Inst* i) = 0;         // includes terminators
  // the scalar operations of isFloatOp, compares only where their value is needed
  virtual void fop(Inst* i) { fatal("internal: no float '%s' on this target", opName(i->op)); }
  void select(Inst* i);
  // d = a op ~b or b op ~a for an operand under a Not (and-not, or-not, xnor)
  bool logicNot(u16 op, Inst* d, Inst* a, Inst* b);
  // FAdd, FSub, FMul or FDiv by its op of ops
  void floatArith(Inst* i, const u16 (&ops)[4], i64 imm);
  // standard ABI hooks for stdEntry/stdCall/stdTailCall/stdRet/stdArg (opt-in per backend)
  u16 stLdW = 0, stStW = 0, stLdF32 = 0, stStF32 = 0, stLdF64 = 0, stStF64 = 0;
  u32 inargReg = 0;  // 0: spReg
  i64 inargOff = 0;
  u32 inargFlag = MF_INARG;  // 0: not from the frame
  virtual u32 abiArgBit(const ArgLoc&) { return 0; }
  virtual u32 abiReg(Inst* i) { return reg(i); }
  virtual u32 abiArgReg(const ArgLoc&) { fatal("internal: no abiArgReg"); }
  virtual u16 abiStackOp(const ArgLoc&, u8 ty, bool load);
  virtual void abiStoreArg(const ArgLoc& l, u32 val, u8 ty, bool inarg);
  virtual void abiMoveArg(const ArgLoc& l, u32 val, u8 ty, bool) { selMov(abiArgReg(l), val, ty); }
  virtual void abiMoveRet(u32 dst, const ArgLoc& l, u8 ty) { selMov(dst, abiRetReg(l), ty); }
  virtual u32 abiRetReg(const ArgLoc& l) { return abiArgReg(l); }
  virtual u32 abiRetBit(const ArgLoc& l) { return abiArgBit(l); }
  void stdArg(Inst* i);
  virtual void abiCallInd(MInst& c, u32 tgt) {
    c.nu = 1;
    c.r[0] = tgt;
  }
  virtual void abiCallDir(MInst& c, u32 sym) { c.sym = sym; }
  virtual bool abiSortArgs() { return false; }
  virtual u32 abiArgOrder(const ArgLoc&) { return 0; }
  u32 abiMoveArgs(Inst* i, u32 first, const Vec<u32>& av, const Vec<ArgLoc>& al, bool tail);
  // inarg: the register (its bit in aux) with the address for inargReg
  void stdEntry(u16 opEntry, u32 inarg = 0, u32 aux = 0);
  // a definition with '...' that reads its arguments (isVaArea), its save area in the frame
  const VaDesc* va = nullptr;
  i32 vaSlot = -1;
  // f(location, type) for the registers va_start saves, those behind the parameters'
  template <class F>
  void vaRegs(F g) {
    for (u32 c = 0; va && c < countof(va->regs); c++)
      for (u32 by = 1 + va->regs[c].pairs, k = (c ? f.abi.nfr : f.abi.ngr) / by * by; k < va->regs[c].n; k += by) {
        ArgLoc l;
        l.fp = c;
        l.reg = (u16)(va->regs[c].first + k);
        l.off = va->regs[c].off + (i32)k * va->regs[c].step;
        l.vec = isVecTy(va->regs[c].ty) ? (u8)va->regs[c].step : 0;
        g(l, va->regs[c].ty);
      }
  }
  void vaSave();
  // the area's address where the slot is not aligned enough, else 0
  virtual u32 vaBase() { return 0; }
  void selVaArea(Inst* i);
  void stdCall(Inst* i, u16 opCall, u16 opCallR);
  void stdTailCall(Inst* i, u16 opTail);
  // of a system call that names a library's function: its arguments as the C
  // ABI places words and floats (arm64-macos: beyond the registers 8 bytes each)
  virtual void importSig(Inst* i, CallSig& g);
  void stdRet(Inst* i, u16 opRet);
  void stdSyscall(Inst* i, u16 op, u16 mvOp, u32 nrReg, u32 retReg, const u32* sysRegs, u32 nRegs, u32 lastReg = ~0u);
  // AtomicRmw (imm AO_FENCE: a fence without operands, aux its Fence) and AtomicCmpXchg as the
  // pseudo instructions rmw and cas (aux the size, rmw's imm the operation)
  // on fixed registers: the address in ptr, rmw's operand in val, the
  // expected and the desired value in exp and des, the old value in ret
  struct AtomicRegs {
    u16 rmw = 0, cas = 0;
    u32 ptr = 0, val = 0, exp = 0, des = 0, ret = 0;
  };
  void stdAtomic(Inst* i, const AtomicRegs& r);
  // plain loads and stores by memOps; access fills in the address operand
  // m.r[bi] (1 of loads, 0 of stores, fl: a float) or an update form
  MemOps memOps;
  virtual void access(MInst& m, Inst* i, u32 bi, bool fl) {}
  void stdLoad(Inst* i);
  void stdStore(Inst* i);
  // a compare-exchange's expected value as the target's comparison reads it
  virtual u32 casExpected(Inst* i) { return reg(i->args[1]); }
  // a condition its branch computes itself (compares; targets add theirs)
  virtual bool foldsBranch(Inst* c) { return isCmp(c->op); }
  // a condition its select computes itself (targets with select instructions)
  virtual bool foldsSelect(Inst*) { return false; }
  // a condition that user u (an add, subtract or negation of its 0/1
  // value) computes itself: adc/sbb on x86, cinc/csetm on AArch64
  virtual bool hasFoldsUse() { return false; }
  virtual bool foldsUse(Inst* c, Inst* u) { return false; }
  // marks the parts of conditions the target computes in one (F_PART)
  virtual void prepare(Block*) {}
  virtual void foldMore(Block*) {}
  // an And the target tests against 0 in its compare (x86 test, AArch64 tst)
  virtual bool testsAnd(Inst* a, Inst* u) { return false; }
  // of == or != 0 of an And used only there: the And (F_AND), else null
  Inst* tested(Inst* c);
  // the users but debug markers, counted up to 3: none, one, two or more
  static u32 realUsers(Inst* x);
  // an f32 lane that only splats take, from its vector
  static bool splatted(const Inst* x);
  // a condition of its block that each of its selects and its branch
  // compute again themselves
  bool foldable(Inst* c, Block* b);
  // the first user that is not a debug marker
  static Inst* realUser(Inst* x);
  // bit-mux patterns in one block:
  //   Xor(ev, And(Xor(tv, ev), m))         -> s0 = And, s1 = inner Xor, s2 = null
  //   Or/Xor(And(tv, m), And(ev, Not(m)))  -> s0 = And0, s1 = And1, s2 = Not
  // forms: bit 0 = Xor-And-Xor, bit 1 = And-Not-And
  struct BitMux {
    Inst *tv = nullptr, *ev = nullptr, *m = nullptr;
    Inst *s0 = nullptr, *s1 = nullptr, *s2 = nullptr;
  };
  static bool matchBitMux(Inst* i, BitMux& r, u32 forms = 3);
  // vector lane compare matchers shared across x86 (AVX-512), AArch64 (SVE), and RVV
  static bool vecTestsOnly(Inst* x);
  static bool vecFusedEq(Inst* e);
  static bool vecFusedMaskAcc(Inst* e);
  static bool disjSlotGlobal(Inst* a, Inst* b);
  static bool touchesMemory(Op op);
  bool hasVecOps() const;
  // group adjacent narrowing VStores (2-way 8B or 4-way 4B) into 16B packs
  void groupNarrowVStores(Vec<u32>& gid, Vec<u8>& gpos, Vec<u8>& glen,
                          bool (*ok)(Inst*, void*), bool (*match)(Inst*, Inst*, u32, u32, void*),
                          u32 (*onGroup)(Inst*, void*), void* ctx);
  // the block of b's jump table, its entries the successors' offsets
  u32 table(Block* b);
  enum : u8 { JT_IDX = 1,         // indexed load: ld e, [t + idx/s (<< 2)] with base/index/shift
              JT_RAW_IDX = 2,     // indexed load as putR(ld, e, t, s) without base/index fields
              JT_SH2_BASE = 4,    // sh2add(p, t, idx) instead of sh2add(p, idx, t)
              JT_2ADDR_SHL = 8,   // 2-address shift: copyTo(s, a); put2i(shl, s, 2)
              JT_2ADDR_ADD = 16,  // 2-address add: put2(add, e, t)
              JT_LAB_TEMP = 32,   // lab needs a second temp def (SPARC PIC)
              JT_ABS = 64         // entries of the targets' addresses: what ld loads is the jump's operand
  };
  struct JumpTableOps {
    u16 lab = 0, ld = 0, add = 0, jr = 0;
    u16 shl = 0, sh2add = 0, sext = 0;
    u8 flags = 0;
    i64 sh2imm = 0, sextImm = 0;
    u32 labBase = 0;
  };
  void stdJumpTable(Inst* i, const JumpTableOps& jt);
  void phiCopies(Block* b);
  u32 predOf(Block* s, Block* b);

  // a variable location marker; constants and addresses need no code
  static constexpr u32 PENDING = 1u << 31;
  void dbg(Inst* i);
  void safepoint(Inst* i);
  void run();
};

inline LazyReg::operator u32() && { return mat ? s->regNow(i) : s->vNow(i); }
inline u32 VReg::get(ISel* s) {
  if (w & 1) {
    Inst* i = (Inst*)(uintptr_t)(w & ~(u64)3);
    w = (u64)(w & 2 ? s->regNow(i) : s->vNow(i)) << 2;
  }
  return (u32)(w >> 2);
}
