// rivr - target interface and codegen pass declarations
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "mir.h"
#include "obj.h"
#include <initializer_list>

// immediates in signed fields of N bits, fitsU16 in an unsigned one
inline bool fits5(i64 v) { return v >= -16 && v <= 15; }
inline bool fits6(i64 v) { return v >= -32 && v <= 31; }
inline bool fits7(i64 v) { return v >= -64 && v <= 63; }
inline bool fits8(i64 v) { return v >= -128 && v <= 127; }
inline bool fits10(i64 v) { return v >= -512 && v <= 511; }
inline bool fits11(i64 v) { return v >= -1024 && v <= 1023; }
inline bool fits12(i64 v) { return v >= -2048 && v <= 2047; }
inline bool fits13(i64 v) { return v >= -4096 && v <= 4095; }
inline bool fits14(i64 v) { return v >= -8192 && v <= 8191; }
inline bool fits16(i64 v) { return v >= -32768 && v <= 32767; }
inline bool fits22(i64 v) { return v >= -(1 << 21) && v < (1 << 21); }
inline bool fits32(i64 v) { return v >= INT32_MIN && v <= INT32_MAX; }
inline bool fitsU16(i64 v) { return v >= 0 && v <= 0xffff; }

// A backend's opcodes are one list, its ops.def: a line OP(opcode, "name",
// sched, fmt, base, flags), what is left out at the end 0, that its header
// expands to the enum and its emitter to the names and the table of OpRow
enum OpFlag : u8 { OF_IMP = 1,    // implicit operands (Target::operands)
                   OF_INV = 2 };  // builds a constant or an address (Target::invariant)
template <class T>
struct OpRow {
  T base;         // the encoding fmt completes
  u16 sched;      // scOp, scLd, scSt; 0: schedInfo's own cases
  u8 fmt, flags;  // the emitter's format, 0: its own case; OpFlag and the backend's
  constexpr OpRow(u16 sched = 0, u8 fmt = 0, T base = 0, u8 flags = 0) : base(base), sched(sched), fmt(fmt), flags(flags) {}
};

struct ImpOpBits {
  u64 w[8] = {};
  template <class T, u32 N>
  constexpr ImpOpBits(const OpRow<T> (&ops)[N]) {
    static_assert(N <= 512, "impOpBits covers opcodes 0..511");
    for (u32 op = 0; op < N; op++)
      w[op >> 6] |= (u64)(ops[op].flags & OF_IMP) << (op & 63);
  }
};

// For discovery, collect the same names that extension selection tests.
struct ExtQuery {
  std::string_view name;
  Vec<const char*>* names = nullptr;
  bool match(const char* candidate) const {
    if (names) {
      for (const char* s : *names)
        if (std::string_view(s) == candidate)
          return false;
      names->push(candidate);
      return false;
    }
    return name == candidate;
  }
};

struct ExtEntry {
  const char* name;
  u32 ext;
  u64 features;
};

// Generic helper families the target supplies. MUL and DIV use the target word size.
enum HelperOp : u8 { RH_MUL = 1,
                     RH_MUL64 = 2,
                     RH_DIV = 4,
                     RH_SQRT = 8 };

struct RuntimeHelpers {
  u8 provides;
  const char* source;
};

struct FrameSpec;
struct FrameResult;
struct StdFrameOps;

// Compact 16-bit scheduler classification entry:
// bits 0..4: OpClass, bit 5: load, bit 6: store, bits 7..9: size code (0=0, 1..7=2^(c-1)),
// bits 10..12: use RES0+0..2 mask, bits 13..15: def RES0+0..2 mask.
enum : u16 { SC_LOAD = 1 << 5,
             SC_STORE = 1 << 6 };
constexpr u16 scOp(u8 cls, u8 um = 0, u8 dm = 0) { return (u16)(cls | ((u16)um << 10) | ((u16)dm << 13)); }
constexpr u16 scLd(u8 cls, u8 szCode, u8 um = 0, u8 dm = 0) {
  return (u16)(cls | SC_LOAD | ((u16)szCode << 7) | ((u16)um << 10) | ((u16)dm << 13));
}
constexpr u16 scSt(u8 cls, u8 szCode, u8 um = 0, u8 dm = 0) {
  return (u16)(cls | SC_STORE | ((u16)szCode << 7) | ((u16)um << 10) | ((u16)dm << 13));
}

// the load and store of a spill slot and what both carry
struct SpillForm {
  static constexpr u32 NOBASE = ~0u;  // the slot alone is the address
  u16 ld, st;
  u32 base;
  u32 aux = 0;
  i64 imm = 0;
  u16 flags = 0;  // beside MF_FRAME
};

struct Target : TargetCost, ObjTarget {
  bool slowSextLoad = false;    // CpuModel::slowSextLoad
  bool slowRecord = false;      // CpuModel::slowRecord
  bool slowBitOps = false;      // CpuModel::slowBitOps
  bool incDec = false;          // CpuModel::incDec
  bool leaAgu = false;          // CpuModel::leaAgu
  bool spreadFP = false;        // FP registers spread beyond RegInfo::shortEnc (CT_WAW_FP)
  u16 latFAdd = 0, latFMA = 0;  // default latencies without --cpu (for contraction)
  u8 spreadRegs = 0;            // by RegClass bit: the allocator picks the least recently used register (code scheduled after allocation: in order, dispatch groups)
  // the CPU model whose costs schedule code without --cpu (codegen/cpu.cc;
  // its extensions not implied), null: none
  const char* schedModel = nullptr;
  // extensions of the baseline, comma separated (--cpu -EXT removes one)
  const char* baseExts = "";
  // --- ISA features, ABI and tuning ---
  u8 abiExt = ABI_EXT_TYPE;
  u8 mulDigits = 0;                         // IRModule::mulDigits
  u8 mulImm = 0;                            // IRModule::mulImm
  u64 shAdd = 0;                            // IRModule::shAdd
  u64 shSub = 0;                            // IRModule::shSub
  u8 shAddCls = OC_ALU;                     // the OpClass of shAdd's instructions
  bool balance = false;                     // IRModule::balance
  u32 prefetchAhead = 0, prefetchLine = 0;  // IRModule's
  u8 cloop = 0;                             // IRModule::cloop
  u8 froundModes = 0x1f;                    // IRModule::froundModes
  u8 fminmaxModes = 1u << FMM_ORD;          // IRModule::fminmaxModes
  bool halfFromDouble = true;               // IRModule::halfFromDouble
  bool excessFloat = false;                 // floats wider than their types (x87 without -mieee): IRModule::excess
  bool fpAligned = false;                   // no misaligned float accesses despite FT_MISALIGNED: IRModule::fpAligned
  bool satAbs = false;                      // a scalar absolute value that saturates at the minimum: IRModule::satAbs
  AddrModes addr;                           // IRModule's
  u8 cc = CC_SYSV_X64;                      // CallConv
  u64 features = 0;                         // Feature bits
  u16 fences = FENCES_FULL;                 // IRModule::fences
  VecUnit vec;                              // vector unit for the loop vectorizer (FT_VEC)
  u8 wordLanes = 0;                         // without FT_VEC: lanes in integer words, registers for their values
  u32 stackAlign = 16;                      // what the frames keep
  bool stackOps = false;                    // Op::Alloca, StackSave, StackRestore
  u32 farJump = NPHYS;                      // the register jumps out of reach overwrite, if calls return values in it
  bool frameEdges = false;                  // frameBlocks: epilogues before jumps, without a scratch register
  bool saveApart = false;                   // with frameEdges: callee-saved registers saved where needed (planFrame)
  bool realign = false;                     // frames realigned for slots above stackAlign (without alloca)
  u32 ext = 0;                              // enabled optional ISA extensions, target specific bits
  bool fpu = true;                          // floating point (without: float operations are an error)
  u8 longDouble = RF_64;                    // RealFmt of IT_F128: registers of 80 bits, or pairs of halves from RF_QUAD on (RF_64: none, an error)
  bool longDouble64 = false;                // -mlong-double-64: the long double of C is a double
  bool gotFuncs = false;                    // objects take the addresses of imported and weak functions from the GOT
  bool exceptions = false;                  // C++ landing pads and their tables (without: a try is an error)
  bool softFloat = false;                   // lower f32/f64 to integer soft-float helpers before legalize
  bool softDouble = false;                  // f64 alone
  // __rv_tidiv21 (comp/wide.cc) by an instruction of the target
  const char* div21 = nullptr;
  // freestanding targets: system calls are calls of this runtime function
  const char* syscallFn = nullptr;
  // the runtime function the start code calls: pe: for main's arguments, the
  // address of argc with argv's words after it; ppc-macos: to set up shared libraries;
  // m68k-amigaos: before main, for its stack, and after it to end the program
  const char* argsFn = nullptr;
  bool jit = false;  // for JitImage: thread-local variables in blocks of its own on every system
  // objects: a thread-local variable's address by the C runtime's __emutls_get_address,
  // as GCC's for a target without relocations for them
  bool emuTls = false;
  // no threads: thread-local variables are ordinary ones
  bool oneThread() const { return dos || hunk; }
  bool threadLocals() const { return oneThread() || (tls.any() && (object || tls.start())) || macho || (emuTls && object); }
  // --- register file and codegen hooks ---
  const u64* impOpBits = nullptr;  // opcodes 0..511 with implicit operands (non-set: explicit m.r[] only)
  RegInfo ri;
  struct PoolEnt {
    u64 bits;
    u32 idx, size;
  };
  const IRModule* poolMod = nullptr;
  Vec<PoolEnt> pool;
  virtual void resetPool() {
    pool.clear();
    poolMod = nullptr;
  }
  u32 poolEntry(IRModule& M, u64 bits, u32 size);
  Target();
  virtual ~Target();
  // enables an optional ISA extension by name ("all" for every one), with
  // the features it brings; false if the target has no such extension
  virtual bool enableExt(ExtQuery q) { return false; }
  // the extension without which one of --cpu has no effect, if it is not enabled
  virtual const char* extNeeds(std::string_view name) { return nullptr; }
  // EXT, if only the CPU model brought it, is removed with BASE
  virtual bool extOf(std::string_view ext, std::string_view base) { return false; }
  bool enableExtTable(ExtQuery q, const ExtEntry* tbl, u32 n, bool allowAll = true);
  void initRegs(u8 cls, const u8* order, u32 nOrder, u32 base, u32 s0, u32 s1, u8 sFree = 0);
  void addRange(u8 cls, u32 lo, u32 hi, bool rev = false, bool alloc = true, i8 saved = 0);
  void addRegs(u8 cls, const u8* regs, u32 n, u32 base = 0, bool alloc = true, i8 saved = 0);
  void setRange(RegSet& s, u32 lo, u32 hi);
  void setScratch(u8 cls, u32 s0, u32 s1, u8 sFree = 0);
  void layoutFrame(MFunc& f, const FrameSpec& spec, FrameResult& res);
  // proTail runs after the prologue's saves, epiHead before the epilogue's restores
  void emitStandardFrame(MFunc& f, const FrameResult& res, const StdFrameOps& ops, const Vec<MInst>* proTail = nullptr,
                         const Vec<MInst>* epiHead = nullptr);
  // the CFI of a callee saved register r (DWARF number dw) that out.back() saves at CFA + off or restores
  virtual void savedCfi(Vec<MInst>& out, u32 r, u32 dw, i64 off, bool save);
  void computeFrameNeed(MFunc& f, u32 sp, const Vec<Pair<u32, i64>>& saved, Vec<u8>& need);
  void computeFrameNeedRegs(MFunc& f, u32 sp, const Vec<u32>& saved, const Vec<u32>* saved2, Vec<u8>& need);
  // takes r (and r2) out of class rc's allocation order of f
  void reserveRegs(MFunc& f, u32 rc, u32 r, u32 r2 = ~0u);
  void markCalleeSavedDefs(MFunc& f, u32 watchReg = ~0u, bool* watchSeen = nullptr);
  // a target option -mNAME (as GCC's -m options); false if the target has none such
  virtual bool machineOption(std::string_view name) { return false; }
  virtual RuntimeHelpers helpers() { return {}; }
  // 32-bit: the source of __rv_cas_8 and __rv_load_8, null: under the lock of comp/prelude.cc
  virtual const char* atomic64() { return nullptr; }
  virtual void isel(IRModule& m, IRFunc& f, MFunc& mf) = 0;
  virtual void operands(const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) = 0;
  static bool stdOperands(const MInst& m, const CallOps& c, Vec<u32>& uses, Vec<u32>& defs, bool& clobber, bool pushExplicit = true);
  // the scheduler's view of m (SchedInfo, cleared); the default: a barrier
  virtual void schedInfo(const MInst& m, SchedInfo& s) {}
  static bool applySched(const MInst& m, SchedInfo& s, u16 e, bool checkData = false);
  // the implicit resource (RES0 + k in schedInfo) of the condition flags a
  // compare sets for several users (ISel::flagsHold), 0: none or not shared
  virtual u32 flagsRes() { return 0; }
  // the instructions needed between a and b that the hardware does not
  // interlock (MIPS), a or b null for any instruction
  virtual u32 hazard(const MInst* a, const MInst* b) { return 0; }
  // m adds the constant k to register r in place (r = r + k)
  virtual bool addImm(const MInst& m, u32& r, i64& k) { return false; }
  // memory access m (its displacement m.imm) also encodes displacement d
  virtual bool dispFits(const MInst& m, i64 d) { return false; }
  // m overwrites the return address register outside calls (the frame saves it)
  virtual bool writesRA(const MInst& m) { return false; }
  bool hasEarlyDef = false;
  bool hasBranchDef = false;
  bool hasWritesRA = false;
  // m writes or clobbers the target's flags resource (fast path for ISel::writesFlags)
  virtual bool writesFlags(const MInst& m);
  // m writes its defs as it reads its uses (an i860 pipelined operation
  // reads a source naming its destination as the value it writes): no def
  // shares a register with a use
  virtual bool earlyDef(const MInst& m) { return false; }
  // m branches and writes a register (i860's bla): a spill store after it
  // would run on the fall-through alone, so its defs keep their registers
  virtual bool branchDef(const MInst& m) { return false; }
  // reg holding a value of class cls (x86's xmm and AArch64's v registers
  // hold scalar floats and vectors)
  virtual SpillForm spillForm(u32 reg, u8 cls) = 0;
  MInst spillLoad(u32 reg, u32 slot, u8 cls);
  MInst spillStore(u32 reg, u32 slot, u8 cls);
  // a register copy d = s cheaper than a reload, for a slot s still holds
  virtual bool reloadCopy(u32 d, u32 s, MInst& m) { return false; }
  // true when copy m transfers the whole register (safe to propagate its spill slot)
  virtual bool fullCopy(const MInst& m) { return false; }
  // m reads its use r[j] from spill slot s instead (a memory operand form,
  // MF_FRAME); a def tied to r[j] then goes to the slot too (read-modify-write)
  virtual bool foldSpill(const MFunc& f, MInst& m, u32 j, u32 slot) { return false; }
  // the instructions that saving and restoring one more callee-saved register of a class add to
  // a frame with n of them (calls: and the return address); AArch64 stores and loads pairs
  virtual u32 saveInsns(u8 cls, u32 n, bool calls) { return 2; }
  virtual u32 spillSize(u8 cls) { return 8; }
  // below the size where the stack is aligned less (x86's 32 and 64-byte
  // vectors through unaligned moves)
  virtual u32 spillAlign(u8 cls) { return spillSize(cls); }
  // vector registers spill (spillSize 0: in slots sized at run time, MSlot::scalable) without what
  // scalableSpills needs: the allocation again after reserveScalable took their addressing's registers
  virtual bool vecSpills() { return false; }
  virtual bool scalableSpills() { return false; }
  virtual void reserveScalable(MFunc& f) {}
  virtual bool isCopy(const MInst& m, u32& d, u32& s) = 0;
  // m belongs to its place in the function: its block is not copied
  virtual bool onePlace(const MInst& m) { return m.flags & MF_HERE; }
  // m loads a constant into r[0] alone, so it may run again at each use
  virtual bool remat(const MInst& m) { return false; }
  // m builds a constant or an address from its operands alone (no memory
  // but read-only data, no other state), so it may run wherever they hold
  // the same values: loop-invariant code motion (codegen/licm.cc)
  virtual bool invariant(const MInst& m) { return remat(m); }
  // the instructions m emits (a pseudo address load may take several)
  virtual u32 rematCost(const MInst& m) { return 1; }
  // d = base + (index << shift), for indexed accesses with more spilled
  // operands than scratch registers; only targets with indexed modes
  virtual MInst addIndex(u32 d, u32 base, u32 index, u32 shift) { fatal("internal: no indexed addressing"); }
  // rewrites of the allocated code before scheduling
  virtual void afterAlloc(MFunc& f) {}
  virtual void finalize(MFunc& f) = 0;
  virtual void emit(MFunc& f, Obj& o) = 0;
  // _start: main called (args: with argc and argv from the initial process
  // stack or registers, in its first two argument registers), exit with its result
  virtual void emitStart(Obj& o, u32 mainIdx, u8 mainTy, bool args) = 0;
  u32 startFn(const Obj& o, bool optional = false) const;  // the function argsFn names, ~0u: none
  // after all functions: code their calls need (i386's PC thunks), as
  // functions beyond the module's
  virtual void finishText(Obj& o) {}
  virtual const char* opName(u16 op) = 0;
  // r's name, written into buf of REG_NAME_SIZE bytes where it is not constant
  virtual const char* regName(u32 r, char* buf) = 0;
  // physical register matching name n (with or without leading %/$), ~0u if none
  u32 regByName(std::string_view n) const;
  virtual u8 symKind(u16 op) = 0;
};

void asmOperands(const MFunc& f, const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) __attribute__((cold, noinline));

inline RIVR_NOINLINE void instOperands(Target& T, const MFunc& f, const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) {
  u16 op = m.op;
  u32 nd = m.nd, nu = m.nu;
  if (op == OP_SAFEPOINT || (T.impOpBits && op < 512 && !(T.impOpBits[op >> 6] & (1ull << (op & 63))))) {
    clobber = false;
    u32 dn = defs.n, un = uses.n;
    if (__builtin_expect(dn + nd > defs.cap, 0))
      defs.grow(dn + nd);
    if (__builtin_expect(un + nu > uses.cap, 0))
      uses.grow(un + nu);
    u32 *dp = defs.p, *up = uses.p;
    for (u32 j = 0; j < nd; j++)
      dp[dn++] = m.r[j];
    for (u32 j = nd; j < nd + nu; j++)
      up[un++] = m.r[j];
    defs.n = dn;
    uses.n = un;
    return;
  }
  if (__builtin_expect(op == OP_ASM, 0)) {
    asmOperands(f, m, uses, defs, clobber);
    return;
  }
  T.operands(m, uses, defs, clobber);
}

void verifyMIR(Target& T, const IRModule& M, const MFunc& f, bool allocated);

struct InstOpsView {
  const u32 *dp, *up;
  u32 dn, un;
  bool clobber;
};

inline InstOpsView instOperandsView(Target& T, const MFunc& f, const MInst& m, Vec<u32>& uses, Vec<u32>& defs) {
  u16 op = m.op;
  if (__builtin_expect(op == OP_SAFEPOINT || (T.impOpBits && op < 512 && !(T.impOpBits[op >> 6] & (1ull << (op & 63)))), 1))
    return InstOpsView{m.r, m.r + m.nd, m.nd, m.nu, false};
  uses.clear();
  defs.clear();
  bool clobber = false;
  instOperands(T, f, m, uses, defs, clobber);
  return InstOpsView{defs.p, uses.p, defs.n, uses.n, clobber};
}

Target* targetRV64();
Target* targetRV64Krnl();
Target* targetRV32Krnl();
Target* targetRV32();
Target* targetARM64();
Target* targetARM64MacOS();
Target* targetARM64Krnl();
Target* targetX86_64();
Target* targetX32();
Target* targetX86_64MacOS();
Target* targetX86_64Krnl();
Target* targetX86_64Windows();
Target* targetI386Windows();
Target* targetI386Dos();
Target* targetI386();
Target* targetI386Krnl();
Target* targetPPC64();
Target* targetPPC64BE();
Target* targetPPC64Krnl();
Target* targetPPC64LEKrnl();
Target* targetPPC32();
Target* targetPPC32Krnl();
Target* targetPPC32MacOS();
Target* targetIA64();
Target* targetIA64Krnl();
Target* targetARM32();
Target* targetARM32Krnl();
Target* targetAlpha();
Target* targetAlphaKrnl();
Target* targetMIPS(bool bigEndian, bool n64);
Target* targetMIPS64Krnl();
Target* targetMIPSKrnl(bool bigEndian);
Target* targetSPARC();
Target* targetSPARCKrnl();
Target* targetSPARC64();
Target* targetSPARC64Krnl();
Target* targetM68K();
Target* targetM68KAmigaOS();
Target* targetHPPA();
Target* targetHPPAKrnl();
Target* targetSH4();
Target* targetI860();
Target* targetHPPA64();
Target* targetHPPA64Krnl();
Target* targetAVR();
Target* targetAVR32();
Target* targetBFIN();
Target* targetBFINKrnl();
Target* targetBPF();
Target* targetBPFEB();
void listTargets();
const char* defaultTarget(std::string_view host);
Target* targetByName(std::string_view name);
struct SpillStats {
  u32 stores = 0, loads = 0, folded = 0;
};
// returns the first spill slot
u32 regalloc(MFunc& f, Target& T, SpillStats* stats = nullptr);
// moves invariant constants and addresses out of loops (codegen/licm.cc)
void hoistInvariants(MFunc& f, Target& T);
// removes what selection left without a reader
void deadDefs(MFunc& f, Target& T);
// one copy of the instructions blocks end with alike, after register allocation (codegen/tails.cc)
void mergeTails(MFunc& f, Target& T);
struct CpuModel;
// list scheduling of each block for in-order CPU model C (codegen/sched.cc),
// false if C is none such; the model's cycle estimates before and after add to est
bool schedule(MFunc& f, Target& T, const CpuModel& C, u64* est = nullptr);
// temporary slots whose accesses do not overlap in their block shared, after
// scheduling (codegen/sched.cc)
void shareTempSlots(MFunc& f);
// variable locations for debug info, after finalize
void markSpillWrites(MFunc& f, Target& T);
void debugLocations(MFunc& f, Target& T);
// loop rotation of the final block order (codegen/emit.cc)
void placeBlocks(MFunc& f, Target& T);
// tail duplication after it, where it saves jumps (codegen/emit.cc)
void duplicateTails(MFunc& f, Target& T);

inline bool blockJump(Target& T, const MInst& m) {
  return m.op != OP_TABLE && m.op != OP_ASM && m.op != OP_SAFEPOINT && T.symKind(m.op) == SYM_BLOCK && (!m.nd || (T.hasBranchDef && T.branchDef(m)));
}

// The index of the first jump of a block that other instructions follow, the
// number of its instructions without one. A block may branch twice (a compare
// of two words, a condition of two compares): where its first jump goes,
// nothing of what follows that jump has run. Passes that take a block's values
// or its state at the end for its successors ask this.
inline u32 sideJump(Target& T, const Vec<MInst>& is) {
  u32 at = is.n;
  bool other = false;
  for (u32 k = is.n; k-- > 0;) {
    const MInst& m = is[k];
    if (m.flags & MF_DBG)
      continue;
    bool jump = blockJump(T, m);
    if (jump && other)
      at = k;
    other |= !jump;
  }
  return at;
}
