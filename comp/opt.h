// rivr - SSA optimizer shared state and pass declarations
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "fold.h"
#include "scev.h"
#include "simplify.h"

#ifndef RIVR_NOINLINE
#if defined(__GNUC__) && !defined(__clang__)
#define RIVR_NOINLINE __attribute__((noinline, noclone))
#elif defined(__GNUC__)
#define RIVR_NOINLINE __attribute__((noinline))
#else
#define RIVR_NOINLINE
#endif
#endif

// The passes that --no-pass turns off and --opt-stats counts
// clang-format off
#define OPT_PASSES(X)                                                                               \
  X(simplify) X(dominatingConditions) X(foldBranches) X(mergeBlocks) X(forward) X(cse)              \
  X(hoistCommon) X(inlineMemCalls) X(sroa) X(promote) X(wholeCopies) X(promoteVectors) X(laneSums) X(splatLanes) \
  X(forwardLoads) X(thread) X(boundedIncrements) X(mergeConditions) X(ifConvert)    \
  X(narrow) X(narrowLoads) X(collapsePhiCycles) X(unswitchLoops)                 \
  X(combineAccesses) X(hoistInvariants) X(promoteLoops) X(vectorize) X(vectorizeOuter) X(vectorizeSearches) \
  X(recognizeCrc32) X(splitTrips) X(unrollLoops) X(rotateLoops) X(hoistOuterVRed)      \
  X(unrollRuntime) X(strengthReduce) X(reassociateByRank) X(dfaThread) X(loadPRE) X(sinkLoopStores) \
  X(replaceArrayRefs) X(composeSwitches) X(deadStores) X(narrowCompares) X(narrowDivisions) X(pairDivisions)        \
  X(prefetchLoops) X(slpVectorize) X(splitSums) X(contract) X(reduceIVs) X(countedLoops) X(lftr) X(balanceSums)  \
  X(placeSteps) X(placeLate) X(collapsePhiBlocks)
// clang-format on
enum Pass : u8 {
#define X(n) PS_##n,
  OPT_PASSES(X)
#undef X
      PS_COUNT
};
struct PassStat {
  const char* name;
  bool off = false;
};
struct PassCounts {
  u32 calls = 0, hits = 0;
};
extern PassStat passStat[PS_COUNT];
extern thread_local PassCounts passCounts[PS_COUNT];
// whether the member function changed the function
#define PASS(fn, ...) step(PS_##fn, [&] { return fn(__VA_ARGS__); }, sizeof(#__VA_ARGS__) == 1)

// What follows a pass that changed the function
enum After : u8 {
  CLEAN,     // dead code
  TIDY,      // and simplification
  RELOAD,    // and load forwarding before it
  FIX,       // the fixpoint of the scalar passes
  FIX_LATE,  // without the slots'
  FIX_PURE,  // nor memory's: copies of only tests and pure operations
};

// Per-function epoch and scalar state reset by Opt::resetEpochs() in getOpt().
struct OptEpochs {
  // the function's state where a pass without arguments last found nothing
  struct Idle {
    u64 ir = 0, cfg = 0;
    u8 phase = 0;
  } idle[PS_COUNT];
  u64 wEpoch = 0, zeroEpoch = 0;
  u64 simpEpoch = 0, simpCfgEpoch = 0;
  u64 domHolds = 0;  // the flow graph's epoch up to which the dominator tree holds for its blocks
  u64 domEpoch = 0, domKidsEpoch = ~0ull, loopHeadersEpoch = 0;
  u64 escEpoch = 0, escCfgEpoch = 0;
  u32 writersAt = 0;  // memoryAt's index: IRFunc::writerGen + 1 when built
  u64 aoEpoch = 0;
  u32 aoLeft = 0;  // privateOrigin's steps beyond short walks until the next slotEscapeAnalysis
  u64 blkMemEpoch = 0, blkMemCfgEpoch = 0;
  u64 loadsEpoch = 0, loadsCfgEpoch = 0;
  bool changed = false;
  bool postVec = false;
  bool expanded = false;
  bool wKeep = false;  // inside simplify(): value-preserving rules keep widths sound
  bool simpActive = false;
  u8 simpPhase = 0;      // of the last simplify(), 0: none
  i32 threadBudget = 0;  // copied operations for decisions by known ranges, -1: not yet counted
  Block* evalP = nullptr;
  const Vec<Block*>* evalLoop = nullptr;
  i8 mainCalled = -1;
  u32 globalEscGen = 0;
  u32 slotReachW = 0;
  bool loadsAny = false;  // loads and stores to look at
  bool preValid = false;
};

struct Opt : OptEpochs {
  IRModule* M;
  IRFunc* f;

  Opt(IRModule& m, IRFunc* fn);
  ~Opt();
  void resetEpochs() {
    static_cast<OptEpochs&>(*this) = {};
    rpo = {};
    order = {};
    idom = {};
    domIn = {};
    domOut = {};
    laneReads = false;
    objAt = OBJ_ANALYSIS;
  }
  // -Os and -O1: no transformations that copy code
  bool lean() const { return M->size || M->level < 2; }

  static bool isC(Inst* i) { return i->op == Op::Const; }
  static bool isK(Inst* i, i64 v) { return isC(i) && !isFloatTy(i->ty) && i->imm == v; }
  void kill(Inst* i);
  void replace(Inst* i, Inst* by);
  void toConst(Inst* i, i64 v, u8 ty);
  Inst* constBefore(Inst* at, i64 v, u8 ty);
  void setArg(Inst* i, u32 n, Inst* v, bool remove = true);  // remove: i from the users of its operand
  void addArg(Inst* i, Inst* v);
  static bool binary(Op o);
  static bool unary(Op o);
  static bool invert(Inst* c);
  bool rodata(u32 g, i64 off, u32 n, u64& v);
  bool rodataFunc(Inst* b, i64 off, u32& fnIdx, u32 depth = 0, Inst** seen = nullptr, u32 nseen = 0);
  bool foldLoad(Inst* i);
  bool devirtCall(Inst* i);

  // --- known bits / value bounds ---
  struct ValBounds {
    u8 u, s;  // unsigned bit width (0..W), signed bit width (1..W; 0 unvisited)
    bool isBool() const { return u <= 1; }
    bool nonNeg(u32 w) const { return u < w; }
    bool fitsU(u32 b) const { return u <= b; }
    bool fitsS(u32 b) const { return s <= b; }
    bool fits(u32 b, bool sign) const { return sign ? s <= b : u <= b; }
    u64 uMask() const { return lowMask(u); }
    bool operator==(ValBounds o) const { return u == o.u && s == o.s; }
  };
  // a value's bounds while generation gen stands; st: its state in solveBounds
  struct BoundsEnt {
    ValBounds b;
    u8 gen, st;
  };
  // upper bounds on the unsigned and signed bit widths of word x by its
  // operation alone (operands unknown)
  ValBounds boundsOf(Inst* x);
  // known unsigned and signed widths of the words of f: found when asked
  // for, kept while irEpoch stands
  Vec<BoundsEnt> btab;
  Vec<u32> bLow;  // by id in solveBounds: the lowlink, then a phi's inductionWidth
  u8 bGen = 0;
  u32 inductionWidth(Inst* p);
  void syncBounds();
  bool boundsKnown(Inst* a);
  void solveBounds(Inst* root);
  RIVR_NOINLINE ValBounds bounds(Inst* x);
  u32 width(Inst* x) { return bounds(x).u; }
  u32 signWidth(Inst* x) { return bounds(x).s; }
  bool foldMaskedCmp(Inst* i);
  bool foldRemZero(Inst* i);
  bool knownBits(Inst* i);
  bool foldUAddSat(Inst* i);
  bool foldAbsMinMax(Inst* i);
  bool foldClamp(Inst* i);
  bool foldBitToggle(Inst* i);
  bool foldSelectArms(Inst* i);
  RIVR_NOINLINE bool mutate1(Inst* i, Op op, Inst* a);
  RIVR_NOINLINE bool mutate2(Inst* i, Op op, Inst* a, Inst* b);
  RIVR_NOINLINE bool mutate2K(Inst* i, Op op, Inst* a, i64 k, u8 ty = IT_W);
  RIVR_NOINLINE bool toUnary(Inst* i, Op op, Inst* a);
  bool foldLinear(Inst* i);
  RIVR_NOINLINE bool simplifySelect(Inst* i);
  RIVR_NOINLINE bool simplifyPhi(Inst* i);
  RIVR_NOINLINE bool chosenExtended(Inst* i);
  bool choose(Inst* i);
  bool sameShifted(Inst* i);
  bool negCount(Inst* i);
  bool bitValue(Inst* i);
  bool composeSwitch(Block* b);
  bool simplifyInst(Inst* i);
  Vec<Inst*> simpWl;
  Vec<u8> simpIn;
  void simpPush(Inst* x);
  void simplify();

  // --- reassociation by rank (Briggs and Cooper, "Effective partial
  // redundancy elimination", PLDI 1994) ---
  Vec<u64> rank;           // by id: the block's order in RPO, then the depth in it
  Vec<u32> phiNo;          // by id: the phi's number in RPO
  Vec<Vec<u64>> feedBits;  // by 64 phis: feeds(), empty until asked for
  Vec<u32> seenAt;         // stamps
  Vec<u32> treeAt;         // stamps: the operations of the current tree
  Vec<u64> height;         // by id: of the current tree's operations
  Vec<u64> fedMemo;        // by id: tree stamp, the depths found unfed from and fed up to
  Vec<i32> outerLoop;      // by block id: the outermost loop's header, -1 none
  u32 stamp = 0, tree = 0;
  u64 rankOf(Inst* x);
  Inst* emit(Op op, Inst* x, Inst* y, Block* b, u32& j, Loc loc);
  void ranks();
  void outerLoops();
  const Vec<u64>& feeds(u32 g);
  // x is an inner node of r's tree: of its operation, its one user in the tree
  static bool innerOf(Inst* x, Inst* r) { return x->op == r->op && x->ty == r->ty && x->bb == r->bb && irRealUsers(x, 2) == 1; }
  bool factor(Op out, Vec<Inst*>& ls, Block* b, u32& j, const Loc& loc);
  void place(Block* b, u32 lo, u32 from, u32 to);
  u32 liveLeaves(const Vec<Inst*>& xs, Block* b, u32 lo, u32 k, bool chain);
  bool reassociateByRank();
  void foldBranch(Block* b);
  void foldBranches();
  void foldSwitch(Block* b, Inst* t);

  // --- if-conversion ---

  // A branch to two sides that join in J (a diamond, or a triangle with
  // one side J itself), where J merges a word per side in its phis, becomes
  // the sides' operations in the branch's block and a Select per phi (Allen
  // et al., "Conversion of control dependence to data dependence", 1983).
  // Each side has at most IFC_MAX operations that are pure, read no memory
  // and cannot trap: the path not taken adds at most IFC_MAX operations,
  // less than a branch that may be mispredicted.
  static const u32 IFC_MAX = 3;
  // by cost: operations followed for a carried cycle; permille mispredicted of branches on a compare with a constant
  // and of two values (measured: HISTORY.md), a misprediction's cycles, instructions per cycle without a CPU model
  static const u32 IFC_WALK = 32, IFC_MISS = 20, IFC_MISS_VAR = 80, IFC_PENALTY = 15, IFC_WIDTH = 6;
  // selects for a branch: their operations, the mask's they share, all of them range operations
  struct SelectCost {
    u32 ops = 0, mask = 0;
    bool range = true;
  };
  void selectOps(Inst* c, Inst* a0, Inst* a1, SelectCost& k);
  u32 cycleLatency(Block* J, u32 k0, u32 k1, Inst* c);
  bool selectPays(Inst* t, const SelectCost& k, u32 lat, u32 c0, u32 c1);
  bool side(Block* s, Block* B, Block* J, u32& cost);
  void hoist(Block* s, Block* B);
  void ifConvert();

  // --- merged conditions ---

  // A branch on a compare of x with a constant to O or to B, where B only
  // branches on another such compare of x to O or to F: x reaches O for
  // the union of both sets. Sets are wrapped intervals of
  // W-bit words, so the union, or its complement, becomes one compare: an
  // interval [lo, lo + len] (x - lo) <=u len, two values d apart for a
  // power of two d ((x - lo) & ~d) == 0 (c >= '0' && c <= '9', c == 'E' || c == 'e').
  struct Ival {
    u64 lo, len;
  };  // len + 1 values from lo, modulo 2^W
  u64 wmask() { return lowMask(M->wordBits); }
  bool condSet(Inst* c, Inst*& x, Ival& s);
  Ival complement(Ival s);
  bool unite(Ival a, Ival b, Ival& u);
  Inst* inSet(Inst* at, Inst* x, Ival s);
  // a set of words as sorted intervals [lo, hi], disjoint and not adjacent
  struct Range {
    u64 lo, hi;
  };
  void toRanges(Ival s, Vec<Range>& r);
  void uniteRanges(Vec<Range>& a, const Vec<Range>& b);
  void complementRanges(const Vec<Range>& a, Vec<Range>& c);
  bool asIval(const Vec<Range>& r, Ival& s);
  Inst* opBefore(Inst* at, Op o, Inst* a, Inst* b);
  Inst* wordBefore(Inst* at, u64 v);
  Inst* kBefore(Block* A, u64 v) { return constBefore(A->term(), canonW((i64)(v & wmask()), M->wordBits), IT_W); }
  // a test of one compare: an interval, or the values lo and lo + d (a
  // power of two)
  struct Test {
    Ival iv;
    u64 d;
  };
  void testsOf(const Vec<Range>& r, Vec<Test>& t);
  bool masked(const Vec<Range>& r);
  Inst* inMask(Inst* at, Inst* x, const Vec<Range>& r);
  Inst* emitTest(Inst* at, Inst* x, const Test& te, u64 m);
  bool setOf(Inst* c, Inst*& x, Vec<Range>& r, u32& n, u32 depth);
  // (x & m) == k
  struct MaskTest {
    Inst* x;
    u64 m, k;
    u32 sign;  // the width of a test of the sign, else 0
  };
  bool maskTest(Inst* c, bool neg, MaskTest& t);
  static bool joinMasks(const MaskTest& a, const MaskTest& b);
  Inst* emitMasks(Inst* at, const MaskTest& a, const MaskTest& b, bool neg);
  bool joinTests(Inst* i);
  void mergeConditions();
  void mergeBlocks();
  void forward(const Vec<u8>* only = nullptr);
  bool collapsePhiBlocks();

  // --- dominator based common subexpression elimination ---

  Slice<Block*> rpo;
  Vec<Block*> headerList;      // natural loop headers in rpo order
  Slice<i32> order, idom;      // by block id
  Vec<i32> firstKid, nextSib;  // dominator tree children as intrusive sibling lists
  Slice<u32> domIn, domOut;    // Euler-tour timestamps on the dominator tree
  void dominators();
  void verifyDom(Block* a, Block* b);
  void ensureDomKids();
  // enter(b) before and leave(b) after the blocks that b dominates (after ensureDomKids())
  template <class In, class Out>
  void domWalk(In&& enter, Out&& leave) {
    for (u32 b = 0;;) {
      enter(f->blocks[b]);
      if (firstKid[b] >= 0) {
        b = (u32)firstKid[b];
        continue;
      }
      for (;;) {
        leave();
        if (!b)
          return;
        if (nextSib[b] >= 0)
          break;
        b = (u32)idom[b];
      }
      b = (u32)nextSib[b];
    }
  }
  const Vec<Block*>& loopHeaders();  // of the current flow graph
  bool hasLoops() { return loopHeaders().n != 0; }

  // chained hash table, scopes undo their insertions in LIFO order
  struct Entry {
    u64 h;
    Inst* i;
    i32 next;
    u32 callGen;
  };
  Vec<Entry> ents;
  Vec<i32> heads;
  static bool samePhi(Inst* x, Inst* y);
  void cse();

  // by the last dominators(), of the blocks that tree has: under --verify-ir
  // an error where the flow graph changed since but for edges split
  bool dominates(Block* a, Block* b) {
    if (M->verifyIr)
      verifyDom(a, b);
    return a == b || (domIn[a->id] <= domIn[b->id] && domIn[b->id] < domOut[a->id]);
  }

  // --- code hoisting ---

  // What both successors of a branch do, each with the branch's block as its
  // only predecessor, runs once: values, loads and the stores both begin
  // with at that block's end (anticipated on every path: Morel and Renvoise,
  // "Global optimization by suppression of partial redundancies", CACM 1979;
  // Muchnick, "Advanced Compiler Design and Implementation", 1997, 13.5),
  // the stores to one address both end with in their join, of a phi where
  // the values differ. Loads and divisions only from before a side effect
  // that stays; constants and addresses go along. Only where that leaves a
  // side with nothing but its jump or both with what if-conversion takes,
  // or for size: otherwise nothing runs less often and the values live
  // longer, so they stay as late as they are (Knoop, Ruething and Steffen,
  // "Lazy code motion", PLDI 1992).
  struct HEnt {
    u64 h;
    Inst* i;
    i32 next;
  };
  static bool leaf(Inst* i) { return !i->args.n && numberable(i); }
  static bool ordered(Inst* i);
  static bool effect(Inst* i) { return !i->dead && !isPure(i) && i->op != Op::DbgValue; }
  static bool sameOperand(Inst* a, Inst* b) { return a == b || (leaf(a) && leaf(b) && valueEqual(a, b)); }
  static bool sameOp(Inst* x, Inst* y);
  static void moveToEnd(Inst* i, Block* B);
  void hoistCommon();

  // --- SSA repair ---

  // A value defined in several blocks (a copy of its instruction, or a
  // value standing in for it): every use outside them reads the
  // definition that reaches it, with new phis where definitions meet
  // (Braun et al., "Simple and Efficient Construction of SSA Form").
  struct Repair {
    Opt& o;
    u8 ty = 0;
    Vec<Inst*> end, phi;  // by block id: value at the end, phi at the entry
    Vec<u32> endGen, phiGen, defGen;
    Vec<u32> ends, phis;  // the blocks with a value at the end / phi at entry
    Vec<Inst*> us, own;
    Vec<u32> seen;
    Vec<Block*> chain;
    u32 gen = 0, seenGen = 0;
    bool numbered = false;
    Inst* none = nullptr;  // the value before any definition, if there is one
    Inst* dead = nullptr;  // the value in blocks left unreachable, if any
    explicit Repair(Opt& op) : o(op) {}
    Repair(Opt& op, u8 t) : o(op) { reset(t); }
    void reset(u8 t);
    Inst* getEnd(u32 id) const { return endGen[id] == gen ? end[id] : nullptr; }
    Inst* getPhi(u32 id) const { return phiGen[id] == gen ? phi[id] : nullptr; }
    bool isDef(u32 id) const { return defGen[id] == gen; }
    void setEnd(u32 id, Inst* v) {
      if (endGen[id] != gen)
        ends.push(id);
      end[id] = v;
      endGen[id] = gen;
    }
    void setPhi(u32 id, Inst* v) {
      if (phiGen[id] != gen)
        phis.push(id);
      phi[id] = v;
      phiGen[id] = gen;
    }
    void define(Block* b, Inst* v) {
      setEnd(b->id, v);
      defGen[b->id] = gen;
    }
    void subst(Inst* old, Inst* nw) {
      for (u32 k : ends)
        if (end[k] == old)
          end[k] = nw;
      for (u32 k : phis)
        if (phi[k] == old)
          phi[k] = nw;
    }
    Inst* atEnd(Block* b) {
      Inst* v = getEnd(b->id);
      return v ? v : atEntry(b);
    }
    Inst* atEntry(Block* b, bool make = true);
    // a copy of the constant x in the entry block
    Inst* entryConst(Inst* x);
    // the uses of v outside the defining blocks and the blocks in skip
    void rewrite(Inst* v, const Vec<u8>* skip = nullptr);
    // x of block b also comes as nx from its copy c: every use of x reads the
    // definition that reaches it. Uses in b read x; those that c kept of x
    // (it runs before b on a path through a loop's header) what c is entered
    // with; a phi reads at the end of its predecessor.
    void copied(Block* b, Inst* x, Block* c, Inst* nx);
  };
  void swapArg(Inst* u, Inst* v, Inst* r);
  bool edgeValue(Block* T, u32 k, Inst* x, i64& v, bool& exact, u32 depth);

  // Value ranges known on an edge (as Bodik, Gupta and Soffa, "Interprocedural
  // conditional branch elimination", PLDI 1997, within a function): the conditions of the branches that lead to it.
  struct Known {
    i64 slo, shi;  // signed, of the compare's width
    u64 ulo, uhi;
    SmallVec<i64, 8> ne;
  };
  struct Fact {
    Inst* c;
    bool v;
  };
  void edgeFacts(Block* T, u32 k, Vec<Fact>& fs);
  void factsAt(Block* b, Vec<Fact>& fs);
  static bool cmpConst(Op op, Inst* a0, Inst* a1, Inst*& x, i64& c, bool& swapped);
  static bool holds(Op op, bool swapped, i64 v, i64 c);
  bool edgeDecides(Block* T, u32 k, Inst* q, i64& out);
  bool decides(const Fact* fp, u32 nf, Op op, Inst* a0, Inst* a1, u32 imm, i64& out, bool rev = false);
  bool decides(const Vec<Fact>& fs, Op op, Inst* a0, Inst* a1, u32 imm, i64& out) {
    return decides(fs.p, fs.n, op, a0, a1, imm, out, false);
  }
  void dominatingConditions();

  // A block of phis and a few pure operations that ends in a branch its
  // predecessor p already decides: p goes to the known target through a
  // copy of the block, which folds to a jump. Loop headers stay, their
  // shape is the vectorizer's and loop rotation's.
  void thread();
  void threadEdge(Block* T, u32 k, Block* S, Repair* r, Vec<Pair<Block*, Block*>>* placed);

  // --- increments that cannot wrap ---

  // x is a b-bit value extended to the word as SExt (sign) or ZExt would: by its bounds, or as an
  // increment that fits or a phi of such ones (depth bounds the walk; the dominators must be
  // current); a phi already on the walk's path is assumed so (a cycle adds no values)
  struct ExtStep {
    Inst* x;
    u32 b;
    bool sign;
  };
  Vec<ExtStep> extPath;
  bool extendedFrom(Inst* x, u32 b, bool sign, u32 depth = 4);
  bool below(Inst* c, bool truth, Inst* v, u32 b, bool sign, bool dec, u32 depth);
  bool guardedBelow(Block* B, Inst* p, u32 b, bool sign, bool dec, u32 depth);
  bool edgeBelow(Block* blk, u32 k, Inst* v, u32 b, bool sign, bool dec, u32 depth);
  bool stepOf(Inst* x, u32 b, bool sign, bool& dec, u32 depth);
  bool fitsIncrement(Inst* x, u32 b, bool sign, u32 depth);
  void signedSteps();
  void boundedIncrements();

  // --- operator strength reduction ---

  // A product t * v of a loop invariant v and t = p or p + c, p an
  // induction variable (a phi of a loop header whose operands from the loop
  // are p or p + s, s a constant or an invariant) and c a constant, becomes
  // q + c * v of one new induction variable q per (p, v): init * v on entry,
  // plus s * v per step (Allen, Cocke and Kennedy 1981; on SSA, Cooper,
  // Simpson and Vick 2001; t as p + c as SCEV's {c, +, s} * v). Unrolled
  // copies' (p + c) * v share q. Word arithmetic wraps alike, so the values
  // are the same. Runs after the loop passes, which analyze the products.
  struct SrUse {
    Inst* u;
    Inst* v;
    i64 c;
  };
  Inst* mulAt(Block* D, Inst* v, Inst* s, i64 c);
  bool strengthReduce();

  // --- DFA jump threading ---

  // A switch on a state that phis carry around a loop, set to constants on
  // the edges into them, dispatches on every transition. For each such
  // edge, a path from it to the switch along which the switch is decided
  // gets a copy of its blocks that ends in a jump to the case; the path's
  // other branches stay as exits of the copy (path duplication, Mueller and
  // Whalley, "Avoiding conditional branches by code replication", PLDI 1995).
  // The copies may make loops irreducible, so this runs after the loop
  // passes. Budgets: blocks and operations per path, and copies of at most
  // as many operations as the function has (it at most doubles; the gain
  // of the copies levels off before).
  static const u32 DFA_PATH = 16, DFA_INSTS = 48;
  struct DfaPath {
    Vec<Block*> blocks;
    Vec<u8> open;  // by place in blocks: its branch was undecided there
    Vec<u8> on;    // by block id
    Vec<i64> val;
    Vec<u8> known;       // by instruction id
    Vec<Inst*> setVals;  // values made known along the path (mark-rolled back)
    Vec<u32> canReachX;  // generation-stamped backward reachability to X
    Vec<Inst*> map;      // scratch clone map (kept null between calls)
    Repair repair;       // reused across dfaClone calls
    u32 reachGen = 0;
    u32 insts = 0;
    u32 steps = 0;
    Block* target = nullptr;
    Inst* state = nullptr;  // from a case edge: the switch's value, case
    i64 stateV = 0;
    bool stateGone = false;  // the path entered the state's phi again, unknown
    bool self = false;       // only paths back to the case they start in
    explicit DfaPath(Opt& o) : repair(o) {}
  };
  bool dfaKnown(DfaPath& d, Inst* x, i64& v);
  void dfaSet(DfaPath& d, Inst* x, i64 v);
  bool dfaSearch(DfaPath& d, Block* from, Block* b, Block* X);
  void dfaClone(Block* P, DfaPath& d);
  Vec<u8> dfaMade;  // by block id: the copies this pass made
  bool dfaThread();
  void inlineMemCalls();
  void unreadSlots();
  void sroa();
  void promoteVectors();
  void laneSums();
  void splatLanes();
  void promote();
  static bool loadExtends(Inst* e);
  void narrowLoads();
  Inst* clone(Inst* i, Block* b);
  Block* blockAfter(Block* after, const Block* like = nullptr) { return irBlockAfter(f, after, like); }
  Block* funnel(Block* H, const Vec<Block*>& ps);

  // --- complete unrolling by evaluation ---

  // A value while a loop is evaluated: unknown, a constant, or the address
  // of a global plus an offset.
  // the address of a global, or of a slot with slot set; data: computed
  // from what a load of constant memory gave
  struct EVal {
    static constexpr bool zeroInit = true;
    u8 k = 0;
    bool slot = false;
    bool data = false;
    u32 g = 0;
    i64 v = 0;
  };
  enum : u8 { EV_NONE,
              EV_CONST,
              EV_ADDR };
  EVal evalOf(Inst* x, const Vec<u32>& inMark, u32 inGen, const Vec<EVal>& env, u32 depth = 0);
  EVal add(EVal a, EVal b);
  EVal evalInst(Inst* i, const Vec<u32>& inMark, u32 inGen, const Vec<EVal>& env);

  // --- memory known at a loop's entry ---

  // The bytes of a private slot or global the loop does not write, as they
  // are at the end of its preheader: a forward dataflow to its fixpoint,
  // one byte map per block (-1 unknown; the meet keeps equal bytes).
  // Constant stores into it set bytes, other stores into it end them,
  // calls end a global's (callees write it by name). At the entry of main
  // globals hold their initial data, unless code calls main.
  struct KnownMem {
    static constexpr bool relocatable = true;
    static constexpr bool zeroInit = true;
    bool slot;
    u32 obj;
    bool ok;
    Vec<i16> bytes;
  };
  Vec<KnownMem> knownMem;
  bool isMainEntry();
  bool known(const EVal& a, u32 n, u64& v);
  bool writes(Inst* i, bool slot, u32 obj, i64& off);
  bool privateAtLoop(u32 slot);
  bool objectPrivateAtLoop(bool slot, u32 obj);
  // memoryAt's index (writerIndex): writers of any object, objects' addresses
  struct ObjAddr {
    u64 key;  // global << 32 | index
    Inst* i;
  };
  Vec<Inst*> sideInsts;
  Vec<ObjAddr> objAddrs;
  Vec<u32> addrSeen;
  Vec<Inst*> objFound;
  u32 addrGen = 0;
  void writerIndex();
  Inst* const* objectAddrs(bool slot, u32 obj, u32& n);
  // where objectPrivateAtLoop's slot is private: by slotPrivateAt, everywhere,
  // nowhere, where objMark is 0
  enum { OBJ_ANALYSIS,
         OBJ_ALL,
         OBJ_NONE,
         OBJ_MARK } objAt = OBJ_ANALYSIS;
  Vec<u8> objMark;
  bool memoryAt(KnownMem& km);
  bool unroll(Block* H, bool onlyDriven, bool inner);
  bool splitTrips();
  bool peelShort(Block* H);
  // SHORT: only by peelShort, DRIVEN: only those whose branches read constant data
  enum Unroll : u8 { ALL,
                     SHORT,
                     DRIVEN };
  bool unrollLoops(Unroll which = ALL);
  bool recognizeCrc32Bit(bool& hasCrc);
  bool widenCrc32Loops();
  bool recognizeCrc32();
  bool rotate(Block* H, LoopHeaders& loops, Repair& r);
  Block* splitEdge(Block* S, u32 k);
  Block* edgeBlock(Block* S, u32 k, u32 j);
  bool splitCritical();
  static bool passes(Inst* v, Inst* x, u32 depth = 0);
  bool separateNested(Block* H, LoopHeaders& loops);
  bool rotateLoops();
  u32 needs(Inst* u, u32 k, u32 du);
  // signed widths cached in stab (signWidths)
  void setZeroAbove();
  void narrow();
  void splitPhis(const Vec<u8>& dem);
  bool signedCompares();
  bool narrowCompares();
  bool narrowDivisions();
  bool pairDivisions();

  // --- redundant loads ---

  // by slot: its address escapes; and for escaping slots, the blocks
  // reached after an escaping use (flow sensitive: before it, no other code
  // holds the address); computed by loads() and the unrolling. By global:
  // its address escapes here now (transformations merge addresses in phis)
  Vec<u8> slotEscapes;
  static inline thread_local Vec<u32> globalEscapes;
  static inline thread_local u32 globalEscSeq = 0;
  Vec<u64> slotReachBits;  // [b->id * slotReachW + (bit >> 6)], as many again: calls that do not keep the address
  Vec<i32> slotBit;        // by slot: bit index in slotReachBits, -1 if none
  Vec<Inst*> aoVal;
  Vec<u32> aoSeen;
  Vec<Inst*> aoWalk;
  u32 aoGen = 0;
  static inline Inst anyObj;  // the object of an address that may be of each: no Slot or Global
  Inst* addrObjSlow(Inst* a);
  Inst* privateOrigin(Inst* a);
  Inst* addrObj(Inst* a) {
    Op op = a->op;
    if (op == Op::Slot || op == Op::Global)
      return a;
    if (op == Op::Add && a->args[1]->op == Op::Const &&
        (a->args[0]->op == Op::Slot || a->args[0]->op == Op::Global))
      return a->args[0];
    if (op != Op::Add && op != Op::Sub && op != Op::Phi)
      return nullptr;
    return addrObjSlow(a);
  }
  void slotEscapeAnalysis();
  void earlyCallTargets();
  void phiUsesFirst();
  bool transientUse(Inst* u, u32 s);
  bool slotPrivateAt(u32 s, Block* b, bool calls = true);
  bool privateObject(Inst* obj);
  bool globalPrivate(u32 g) {
    return globalEscGen && g < M->escapes.n && !M->escapes[g] && g < globalEscapes.n && globalEscapes[g] != globalEscGen;
  }
  bool readOnly(Inst* obj) { return readOnlyObject(*M, obj); }
  bool mayAlias(Inst* s, u32 n, Inst* l, u32 m, Block* at = nullptr, u8 cs = TC_ANY, u8 cl = TC_ANY);
  // whether available access a stands for load l: what may write l's
  // bytes also ended a (a of any class or of l's)
  bool covers(Inst* a, Inst* l) { return !M->strictAlias || !a->tc || a->tc == l->tc; }
  bool forwards(Inst* l, Inst* s);
  bool forwardStore(Inst* l, Inst* s);
  bool forwardCopies(Inst* l, Inst* s);
  static u32 wholeVec(Inst* i);
  static bool sameVl(Inst* a, Inst* b);
  static Inst* copySource(Inst* x);
  bool constVec(const Vec<Inst*>& stores, u32 n, u8 ty);
  Inst* vlAt(Block* b, u32& at, u32 n, u32 size);
  Inst* newVl(Block* b, u32& at, u32 n, u32 size);
  bool oneAccess(const Vec<Inst*>& xs, Inst* a, u32 n, u32& lo, u32& hi);
  bool wholeCopies();
  bool vecSlots();
  bool laneReads = false;  // forwardLoads: lanes of stored vectors, once copies are whole
  static bool onlyCopied(Inst* l);
  void toExt(Inst* l, Inst* v);
  struct MemOp {
    Inst* i;
    Inst* obj;
    Inst* base;
    i64 off;
    u32 size;
    u8 tc;
    bool ro, priv;
    bool noop;  // a store of what the memory holds
  };
  struct PreLoad {
    Inst* i;
    u32 op;
    Inst* from;  // what the predecessor provides
  };
  // per-block memory-effect summary, lazily computed and cached by irEpoch/cfgEpoch
  enum : u8 {
    BM_LOAD = 1 << 0,
    BM_STORE = 1 << 1,
    BM_CALL = 1 << 2,
    BM_VOL = 1 << 3,
    BM_NONVOL_STORE = 1 << 5,
    BM_SLOTEND = 1 << 6,  // a slot's scope ends: its accesses are no longer available
  };
  struct BlkMemSum {
    u8 flags;
  };
  Vec<BlkMemSum> blkMem;
  u8 fnMemFlags = 0;
  void ensureBlkMem();
  Vec<MemOp> scrMemOps;
  // per join the loads phis may replace, each for all its predecessors
  Vec<PreLoad> preLoads;
  Vec<u32> preFirst;
  void memOpsOf(Block* b, Vec<MemOp>& ops);
  void describe(MemOp& mo);
  static bool phiLoad(Inst* i);
  bool walkLoads(bool apply, bool pre);
  bool loads(bool pre = false);
  bool loadPRE();

  // --- dead stores ---

  // A store is dead when every path from it overwrites its bytes before
  // anything may read them (Muchnick, "Advanced Compiler Design and
  // Implementation", 1997, 18.10): a backward
  // dataflow to its fixpoint (Kildall) of the bytes of globals and escaping
  // slots written before they are read, intersected over the successors
  // (a call clears them), and of the bytes of other slots that may be read,
  // united: few are in use at a time. Loads read what they may alias; calls,
  // system calls and volatile accesses what other code may reach (a slot after
  // its address escapes, globals); a return reads globals and ends the slots.
  struct Bytes {
    u32 key;
    i64 lo, hi;
  };  // [lo, hi) of slot key / 2 or global (key odd), in order
  bool byWrites(u32 key) const { return (key & 1) || key / 2 >= slotEscapes.n || slotEscapes[key / 2]; }
  static u32 bytesAt(const Vec<Bytes>& v, u32 key, i64 hi);
  static void bytesAdd(Vec<Bytes>& v, Bytes r);
  static void bytesCut(Vec<Bytes>& v, u32 key, i64 lo, i64 hi);
  void bytesMeet(Vec<Bytes>& v, const Vec<Bytes>& w, Vec<Bytes>& t);
  static bool sameBytes(const Vec<Bytes>& v, const Vec<Bytes>& w);
  struct DseOp {
    // to ReadReach: reads of what other code may reach
    enum Kind : u8 { Call,
                     VolObj,
                     ReadReach,
                     Store,
                     Write,
                     LoadObj };
    Inst* i;
    u32 key;
    Kind kind;
    i64 lo, hi;
  };
  static constexpr u32 ANY_KEY = ~0u - 1;
  u32 objKey(Inst* a);  // of the object address a is in, ~0u if unknown, ANY_KEY of anyObj
  u32 accessAt(Inst* a, i64 n, i64& lo, i64& hi);
  void dseBlock(Block* b, const DseOp* ops, u32 nops, Vec<Bytes>& v, bool apply);
  void deadStoresTo();
  void deadStores();
  Inst* insertAt(Block* b, u32 at, Op op, u8 ty, const Loc& loc,
                 Inst* a = nullptr, Inst* c = nullptr, Inst* d = nullptr);
  static bool isVolatileMem(const Inst* i) { return i->vol && !isCall(i->op); }
  static bool clobbers(Inst* i) {
    return i->op == Op::Store || i->op == Op::VStore || i->op == Op::SlotEnd || i->op == Op::LoadTrap || isMemBarrier(i->op) || isVolatileMem(i);
  }
  static constexpr u32 WIDE_BYTES = 8;  // of the widest word a combined access fills
  // element offsets d[k] (multiple of es) cover 0..n-1 once each, shifts are
  // little (8*es*idx) or big endian (8*es*(n - 1 - idx)); 1: LE, 2: BE
  static u32 elemOrder(const i64* d, const u32* sh, u32 n, u32 es);
  // the origin of a word's bytes: byte from[k] of v, zero or anything else
  enum : u8 { BYTE_ZERO = 0xfe,
              BYTE_ANY = 0xff };
  struct ByteMap {
    Inst* v = nullptr;
    u8 from[WIDE_BYTES];
  };
  u32 demand(Inst* v);
  void readMore(Inst* v, u32 n);
  void readArg(Inst* i, u32 k);
  void forgetDemand();
  void forgetBounds(Inst* x);
  ByteMap bytesOf(Inst* x, u32 depth, u32 want = ~0u, u32 steps = 64);
  bool storedBytes(Inst* st);
  bool byteTree(Inst* i);
  bool rotation(Inst* i);
  Vec<u32> stretchOf;  // by id: the last stretch without a store or call combineLoads found it in
  u32 stretch = 0;
  void combineLoads(Block* b);
  void combineStores(Block* b);
  void combineCopies(Block* b);

  // --- block placement ---

  // Static branch probabilities by Wu and Larus ("Static branch frequency
  // and program profile analysis", MICRO 1994, Algorithm 1): a branch with
  // back edges takes them 88% (the loop branch heuristic); a two-way branch
  // combines all of Ball and Larus' heuristics ("Branch prediction for
  // free", PLDI 1993) that apply, each predicting its successor with the
  // hit rate measured there, by Dempster-Shafer; a successor that throws
  // 1/2^20. Successors are seen as the machine code branches, past blocks of
  // only a jump. Block frequencies follow from the loops' cyclic
  // probabilities (their Algorithm 2); an edge weighs its block's frequency
  // times its probability. Chains are formed by Pettis and
  // Hansen's bottom-up placement (1990): the heaviest edges first join the
  // tail of a chain to the head of another (not back edges, which stay the
  // branch at a loop's bottom; a loop chain from its testing header is
  // rotated, the header last); from the entry's chain on, the
  // next is the one the placed blocks reach by the heaviest edge.
  Vec<i32> innermost;        // by block id: its innermost loop, -1 none
  Vec<Vec<u32>> loopBlocks;  // per loop: its block ids
  Vec<i32> loopParent;       // per loop: enclosing loop, -1 none
  Vec<i32> loopOfHead;       // by block id: the loop it heads, -1 none
  Vec<Vec<double>> prob;
  bool inLoop(i32 l, u32 bid) const {
    if (l < 0)
      return false;
    for (i32 cur = innermost[bid]; cur >= 0; cur = loopParent[(u32)cur])
      if (cur == l)
        return true;
    return false;
  }
  bool inLoop(i32 l, Block* b) const { return inLoop(l, b->id); }
  static bool calls(Block* b);
  static bool stores(Block* b);
  static bool returns(Block* b);
  static bool throws(Block* b);
  static Block* jumpsTo(Block* b);
  Block* through(Block* b);
  // immediate postdominators (Cooper, Harvey and Kennedy, "A Simple, Fast
  // Dominance Algorithm", 2001) on the reversed graph from a virtual exit
  // (index nb) that the blocks without successors reach; -1 for blocks from
  // which no exit is reached
  Vec<i32> ipdom;
  Vec<u32> pnum;
  Vec<u32> pdomIn, pdomOut;
  void postDominators();
  bool postdominates(Block* a, Block* b) const {
    return pdomIn[a->id] < pdomIn[b->id] && pdomIn[b->id] < pdomOut[a->id];
  }
  bool branchEvidence(Block* b, i8* dir, double* q);
  i32 record(Block* b, Inst* c, i32 l);
  void candidates(Block* b, i8* dir);
  double branchProb(Block* b);
  void branchProbs();
  double edgeProb(Block* b, u32 k) { return prob[b->id][k]; }
  // placeLate(): the gain a move needs, the users of an operand looked at,
  // the blocks walked per block for the loads
  static constexpr double PLACE_GAIN = 1 - 1.0 / 1024;
  static constexpr u32 PLACE_USERS = 16, PLACE_WALK = 32;
  bool overwrites(Inst* i, Inst* x, Inst* obj, bool tbaa = true);
  u32 keptLive(const Inst* x, Block* t);
  void placeLate();
  Vec<u32> loopMark;
  void loopForest();
  void loopDepth(Vec<u32>& depth);
  void sinkCompares();
  void sinkSums();
  void preheaders();
  // a header's predecessors: the latches (back edges) and the others, by dominators LoopHeaders may have kept
  void splitPreds(Block* H, Vec<Block*>& latches, Vec<Block*>& outside, LoopHeaders* kept = nullptr) {
    latches.clear();
    outside.clear();
    for (Block* p : H->preds)
      ((kept ? kept->dominates(H, p) : irDominates(f, H, p)) ? latches : outside).push(p);
  }
  void frequencies(Vec<double>& freq, bool stats = false);
  void layout();
  Inst* make(Op op, Inst* a, Inst* b, Block* bb, const Loc& loc);
  static void putAt(Block* b, u32 j, Inst* x) { b->insts.insert(j, x); }
  static u32 indexOf(Block* b, Inst* x);
  static bool addressOnly(Inst* a, bool fp = false, bool vec = false, u32 depth = 0);
  Inst* addK(Inst* x, i64 k, Block* b, u32& j, const Loc& loc);
  Inst* op2(Op op, Inst* x, Inst* y, Block* b, u32& j, const Loc& loc);
  void sumLeaves(Inst* x, Vec<Inst*>& out, u32& depth, u32 d = 1);
  bool balanceSums();
  bool splitSums();
  Inst* scaleK(Inst* x, i64 m, Block* b, u32& j, const Loc& loc);
  static u32 exactLog2(i64 m);

  // a loop: header H, preheader P (H's one predecessor from outside, pk
  // its index), latches and blocks
  struct Loop {
    Block *H = nullptr, *P = nullptr;
    u32 pk = 0;
    u64 cfgEpoch = 0;
    Vec<Block*> latches;
    Vec<Block*> blocks;
    Vec<u8> in;
  };
  bool loopAt(Block* H, Loop& L);
  Vec<Block*> loopHeads();
  // the loops that loopHeads() finds, those a change left; the dominators are current at each
  struct LoopWalk {
    Opt& O;
    Vec<Block*> heads;
    u32 k = 0;
    LoopWalk(Opt& O) : O(O), heads(O.loopHeads()) {}
    bool next(Loop& L);
  };
  bool invariantOp(const Loop& L, Inst* x, bool uncond);
  Inst* hoistExpr(const Loop& L, Inst* x, Block* P);
  bool liftable(const Loop& L, Inst* x, u32 depth = 0);
  bool hoistInvariants(bool pureOnly = false);
  bool countable(const Loop& L);
  static Inst* ivStep(const Loop& L, Inst* iv);
  static Inst* ivStepReg(const Loop& L, Inst* iv);
  static bool invOp(const Loop& L, Inst* s);
  Inst* invCopy(const Loop& L, Inst* s, Block* P, u32& j);
  using Sym = SymTerm;
  Inst* exitTest(const Loop& L, Inst* x, Inst*& n, bool& down, Block*& T, bool multi = false, bool* contOut = nullptr);
  bool countedAt(const Loop& L, Block* b, Counted& c);
  bool wordTest(Inst* c, Inst* i0, Inst* n);
  bool wordSteps(Inst* c, Inst* i0, Inst* n, i64 step);
  bool guarded(Block* P, Inst* c, Inst* a, Inst* b, Block* to = nullptr, bool ranges = false);
  u32 guardDepth = 0;  // guarded() through phis
  bool everyIteration(const Loop& L, Inst* p, u32 depth = 0);

  // the addresses b + term of iv in a loop, by base and shift: their
  // accesses, the offsets, the costs per iteration in the index form
  // (idx: the sum b + index or a displacement apart; shift: a shift
  // instruction) and as a pointer (ptr: its step, unless an update form
  // takes it, and displacements that do not fit), reg: a pointer would
  // add a live register (the base stays live in the loop, or is none)
  struct Acc {
    Inst* m;
    i64 d;
    bool plain;  // at the register iv or x (shifted): no displacement
  };
  struct Group {
    static constexpr bool relocatable = true;
    static constexpr bool zeroInit = true;
    Inst* b;
    i64 m;
    u32 s;  // log2 of m, 64 if no power of two
    Vec<Sym> sym;
    Vec<Inst*> uses;
    Vec<i64> ks;
    Vec<Acc> acc;
    i64 d0 = 0;
    u8 idx = 0, ptr = 0, reg = 0;
    bool shift = false;
    bool back = false;  // a pre form of a register step: the pointer starts a step before d0
    Block* at;          // the block of a pointer's step
  };
  static bool sameSym(const Vec<Sym>& a, const Vec<Sym>& b);
  void accessesAt(Inst* a, i64 d, bool plain, Vec<Acc>& out, u32 depth = 0);
  void costs(Group& g, const Loop& L, i64 c, bool reg, Block* X, const Vec<Group>& gs, Block* T);
  bool dies(Inst* v, Inst* iv, Inst* cmp, const IdVec<u8>& gone, u32 depth = 0, const Loop* L = nullptr, const Loop* X = nullptr,
            Inst* xs = nullptr);
  bool testMoves(const Loop& L, Block* T, Inst* x, i64 c, u32 mask, bool sc, const Vec<Group>& gs, bool testPre = false);

  // an address constant, materialized anywhere
  static bool symbolic(Inst* x) { return x->op == Op::Global || x->op == Op::Func; }
  bool reduceIVs();
  bool lftr();

  // --- scalar promotion of memory in loops, with loop versioning ---

  // A location at an invariant address X that an innermost loop loads and
  // stores, only at X and in one size and kind of value, lives in a register
  // in the loop: loaded in the preheader, its loads the value reaching them,
  // stored on every exit edge (Lu and Cooper, "Register promotion in C
  // programs", PLDI 1997). Sound
  // as a store of X runs before every exit (its block dominates the exiting
  // blocks; rotated loops run their header once entered): the loop wrote X
  // on every path, the preheader's load reads what that store could. No
  // calls, system calls or volatile accesses in the loop. In vector loops
  // only full, private stack slots of one fixed vector type qualify.
  // Accesses that may alias X but are affine in the iteration t, a + t * s
  // with invariant a and s, in blocks of every iteration (so within one
  // object, without wrapping), in a loop left only by its counted exit test
  // (T iterations), get run-time checks that X's bytes do not overlap theirs
  // over the T iterations; the loop is copied, the copy promotes X when
  // none overlap, the original runs otherwise.

  // v is the same in every iteration of L (constant addresses also in it)
  static bool fixedAddr(Inst* v) { return ::fixedAddr(v); }
  static bool invariant(const Loop& L, Inst* v) { return fixedAddr(v) || !L.in[v->bb->id]; }
  static bool sameAddr(Inst* a, Inst* b) { return ::sameAddr(a, b); }
  Inst* fixedCopy(Inst* v, Block* b, u32& j);
  Inst* affineOp(Op o, Inst* p, Inst* q, Inst* x, bool emit, Block* G, u32& j);
  void promoteIn(const Vec<Block*>& bs, Block* pre, Inst* X, u32 sz, u8 ty, u8 tc, u8 aux = 0, const Vec<u8>* flush = nullptr,
                 bool packed = false);
  void cloneLoop(const Vec<Block*>& body, Block* H, u32 pk, Block* P2, Vec<Block*>& cb);
  void versionLoop(const Loop& L, const Vec<Block*>& body, Inst* c, Block*& P1, Block*& P2, Vec<Block*>& cb);
  bool unswitchLoops(i32& budget, bool early);
  // element-wise loops to scalable vector loops (-O1, FT_VEC)
  bool vectorize();
  bool vectorizeLoops();
  bool vectorizeOuter(bool wide);
  void lowerVectors();
  bool vectorizeSearches();
  bool hoistOuterVRed();

  struct Promo {
    Inst* X;
    u32 sz;
    u8 ty;
    u32 c0, cn;            // chk[c0 ..] the cn accesses that may alias X
    u8 tc;                 // the TypeClass of all accesses of X, else TC_ANY
    u8 aux;                // misaligned flag OR'd across accesses of X
    Inst* load = nullptr;  // X is only read: its first load
  };
  bool countedTest(const Loop& L, Inst*& i0, Inst*& n, bool& down);

  // The checks hold over the iterations of loops around L as well, by the
  // ranges of the whole nest (each access's lowest and highest address, as
  // Polly's run-time alias checks: Doerfert, Grosser and Hack, "Optimistic
  // loop optimization", CGO 2017): checked once before the outermost such
  // loop whose iterations each run L (counted loops, L entered on every
  // path or under a condition invariant in them), as LoopVersioningLICM's
  // one check: where it fails the original loop runs.
  struct Level {
    static constexpr bool relocatable = true;
    static constexpr bool zeroInit = true;
    Loop L;
    Inst *i0, *n, *g;  // counted bounds; g: the condition entering the inner loop
    bool down;
  };
  void nest(Loop& L, Inst* i0, Inst* n, bool down, Vec<Level>& ls);
  bool affineOf(const Loop* single, const Vec<Level>* ls, u32 m, Inst* x, Inst*& a, Vec<Inst*>& s, bool emit, Block* G, u32& j, u32 depth = 0);
  bool nestAffine(const Vec<Level>& ls, u32 m, Inst* x, Inst*& a, Vec<Inst*>& s, bool emit, Block* G, u32& j, u32 depth = 0) {
    return affineOf(nullptr, &ls, m, x, a, s, emit, G, j, depth);
  }
  bool nestCheck(const Vec<Level>& ls, u32 m, const Vec<Promo>& ps, const Vec<Inst*>& chk, bool emit, Block* G, u32& j, Inst*& bad);
  void readIn(const Loop& L, Inst* s, Block* latch, const Vec<Inst*>& acc, Vec<Promo>& ps, Vec<Inst*>& chk);
  bool promoteLoop(Loop& L, Block* G = nullptr, Block* other = nullptr);
  bool promotable(Block* H);
  Block* promotedCopy(Block* H, Inst*& enter);
  bool promoteLoops();
  bool sinkLoopStores();

  // --- scalar replacement of array references across iterations ---

  // In an innermost loop, a load at B + m * iv + k (B invariant, iv a basic
  // induction variable of constant step c) that runs every iteration reads
  // what the latest access to its bytes, d iterations before at k + d * m * c,
  // stored or loaded: that value rotates through d header phis, preloaded in
  // the preheader (Callahan, Carr and Kennedy, "Improving register allocation
  // for subscripted variables", PLDI 1990; Carr and Kennedy, TOPLAS 1994). No calls, volatile or vector stores in the
  // loop; no other store may write the object.
  struct Ref {
    Inst *i, *B;
    i64 m, k;
    i32 blk;
    u32 idx;
    bool before(const Ref& o) const { return blk < o.blk || (blk == o.blk && idx < o.idx); }
  };
  static bool sameBase(Inst* a, Inst* b) { return ::sameBase(a, b); }
  u8 accessTy(Inst* i);
  bool carryLoads(Loop& L, const Vec<Inst*>& ivs, u32 budget);
  bool replaceRefs(Loop& L, const u32* budget);
  bool replaceArrayRefs();
  bool foldOp(Inst* u, Inst* v);
  void endUses(Inst* v, Inst* stop, Vec<Inst*>& out);
  bool within(Inst* v, Block* b, u32 last);
  static bool dependsOn(Inst* v, Inst* from, u32 depth = 0);
  bool foldsRebased(Inst* u, Inst* from, i64 k);
  Inst* rebase(Inst* v, Inst* from, Inst* to, i64 k, Block* b, u32& j);
  void rebaseAccess(Inst* u, Inst* from, Inst* to, i64 k);
  void moveAfter(Block* B, Inst* x, Inst* a);
  bool placeSteps();
  bool prefetchLoops();
  static bool below(Inst* x, u32 b, u32 W);
  bool countedLoops();
  // the rules differ before and after the vectorizer and the expansion
  u8 phase() const { return 1 + expanded + 2 * postVec; }
  // runs a pass: its result, or for a void one whether it set `changed`;
  // a plain one not again on a function in which it found nothing
  template <class F>
  bool step(Pass p, F fn, bool plain = false) {
    PassStat& st = passStat[p];
    Idle &q = idle[p], at = {irEpoch, f->cfgEpoch, phase()};
    if (st.off || M->stopped() || (plain && q.ir == at.ir && q.cfg == at.cfg && q.phase == at.phase))
      return false;
    bool did;
    if constexpr (std::is_void_v<decltype(fn())>) {
      bool had = changed;
      changed = false;
      fn();
      did = changed;
      changed |= had;
    } else
      did = fn();
    if (plain && !did && irEpoch == at.ir && f->cfgEpoch == at.cfg)
      q = at;
    PassCounts& pc = passCounts[p];
    pc.calls++;
    pc.hits += did;
    return did;
  }
  bool clean(bool cyclic = false);
  void follow(After a);
  void forwardLoads() { loads(); }
  void composeSwitches();
  void combineAccesses(bool consts);
  void finish(u32 level);
  void tidy();
  void collapsePhiCycles();
  void fixpoint(bool late = false, bool mem = true);
  void combineConstStores(Block* b);
  u32 flushConst(Block* b, Vec<Inst*>& run, Vec<i16>& bytes, u32 j);
  bool fusable(u8 ty);
  static bool single(Inst* x, Block* b);
  Inst* product(Inst* x, Block* b, bool& neg);
  Inst* negate(Inst* x, Block* b, u32& k);
  bool carried(Inst* i, Inst* c);
  void contract();
  // reusable scratch buffers across hot passes to reduce malloc/free traffic
  Vec<u8> scrDem, scrByte, scrByte2;
  Vec<u32> scrU32, scrU32b;
  Vec<i32> scrI32, scrI32b;
  Vec<i16> scrI16;
  Vec<u64> scrU64;
  Vec<Block*> scrBlocks, scrBlocks2;
  Vec<Inst*> scrInsts, scrInsts2, scrInsts3, scrWl;
  Vec<Fact> scrFacts;
  Vec<HEnt> scrHEnts;
  Vec<Bytes> scrBytes, scrBytes2;
  Vec<Vec<Bytes>> dseIn;
  Vec<DseOp> dseOps;
  Vec<EVal> unrollEnv;
  Vec<i32> unrollSlotOf;
  Vec<Inst*> unrollMap;

  void trimScratch();
  void run();
  void runFast();
};

Opt& getOpt(IRModule& m, IRFunc* f);
