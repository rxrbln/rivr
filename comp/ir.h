// rivr - RISC-like SSA intermediate representation
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "util.h"

// All integer values are machine words (64 bit). Narrow types exist only in
// memory accesses and through explicit SExt/ZExt normalization.
enum class Op : u8 {
  Const,
  Arg,
  Slot,
  Global,
  Func,  // address of function imm
  Add,
  Sub,
  Mul,
  DivS,
  DivU,
  RemS,
  RemU,  // imm 32: of the operands' low 32 bits, extended by sign or zero (FT_DIV32)
  And,
  Or,
  Xor,
  Shl,
  ShrL,
  ShrA,
  RotL,
  RotR,  // imm = width in bits, the result is zero extended from it
  Neg,
  Not,
  Bswap,    // reverses the low imm / 8 bytes, zero extended
  Clz,      // leading zeros of the low imm bits (imm for 0), higher bits ignored
  Ctz,      // trailing zeros of the low imm bits (imm for 0), higher bits ignored
  Popcnt,   // population count of the low imm bits, higher bits ignored
  BitRev,   // reverses the low imm bits, zero extended
  ZBytes,   // bit j set where byte j (by significance) of the word is zero (FT_ZBYTES)
  Crc32,    // CRC-32 step of low 32 bits of args[0] with size (1, 2, 4 or 8) low bytes of args[1]; aux 0 IEEE, 1 Castagnoli
  Clmul,    // low imm bits of carry-less product of low imm bits of args[0] and args[1], zero extended
  ClmulH,   // high imm bits of carry-less product of low imm bits of args[0] and args[1], zero extended
  UAddSat,  // unsigned saturating add of the low imm bits (8, 16, 32 or word), zero extended
  Abs,      // |args[0]|, wrapping at word/lane width; aux 1: args[0] is never the minimum
  SMin,
  SMax,
  UMin,
  UMax,  // signed and unsigned integer minimum and maximum
  Eq,
  Ne,
  LtS,
  LeS,
  LtU,
  LeU,  // imm 32: of the operands' low 32 bits (FT_CMP32), else words
  SExt,
  ZExt,  // imm = source bit width
  Load,
  Store,  // size in bytes, sign for loads
  Phi,
  Call,
  Syscall,
  CallInd,  // call of function address args[0], signature M.sigs[imm]
  Br,
  CondBr,
  Ret,  // CondBr aux: 1 + permille probability of tgt[0] (-O1), 0 unknown
  // multi-way branches, their targets are the block's successors in order:
  // Switch(v, c1, ..., cn) goes to succs[k] for v == ck, else succs[0]
  // (constants ck, until the generic expansion), with imm 0 <= v < imm is
  // known; JumpTable(i) to succs[i] for 0 <= i < succs.n, with imm extra
  // copies of the last entry
  Switch,
  JumpTable,
  // counted loops (FT_CLOOP): CountSet(n) sets the loop count register,
  // CountBr goes to succs[0] while it is not zero (CL_SIGNED: above zero
  // as a signed word), decrementing it, else to succs[1]
  CountSet,
  CountBr,
  // floating point, width from the value type (ty, or the operand ty)
  FAdd,
  FSub,
  FMul,
  FDiv,
  FNeg,
  FEq,
  FNe,
  FLt,
  FLe,  // ordered compares, FNe is true for unordered
  // sign: signed integer side, FToI truncates; with FT_FCVT64 after
  // legalization IToF(lo, hi) converts the integer of two words, FToI imm 1
  // and 2 are the low and high word of the conversion to one; size 4: the
  // result is an integer of at most 32 bits, others are unspecified
  IToF,
  FToI,
  FConv,  // float to float of another width (IRModule::excess: also the same, a rounding)
  // sqrt (correctly rounded), abs, min and max (imm: FMinMaxMode; FMM_ORD
  // default is a < b ? a : b and a > b ? a : b; FMM_NUM IEEE 754-2008
  // minNum/maxNum; FMM_IEEE IEEE 754-2019 minimum/maximum), fused
  // multiply-add a * b + c rounded once (aux 1: one the contraction made,
  // which may also round the product, FT_MADD)
  FSqrt,
  FAbs,
  FMin,
  FMax,
  FMA,
  // args[0] rounded to an integral value of its float type by the FRoundMode
  // imm (IEEE 754 roundToIntegral: NaN, infinities and signed zeros kept)
  FRound,
  // args[0] as a signed word, rounded in the current rounding mode (C's lrint, FT_FRINT)
  FRint,
  // the bits of args[0] as ty: a float as the integer of its width (zero
  // extended in a word), or an integer's low bits as the float ty
  Bitcast,
  // targets below 64 bits
  Ext64,
  Trunc64,  // integer to a wider IR integer type ty (sign), and to a narrower one
  MulHU,    // high half of the unsigned word or lane product
  MulHS,    // high half of the signed word or lane product
  MulHRS,   // (a * b + 0x4000) >> 15 of signed 16-bit lanes (VecUnit::mulhrs)
  Select,   // args[0] nonzero ? args[1] : args[2], words
  CallRes,  // result piece imm (1 and up) of the preceding call
  // debug info: the variable imm now has the value of args (its words, low first),
  // no args means unavailable; not a use for dead code elimination
  DbgValue,
  // vectors: VLen(rem) is min(rem, lanes) lanes of imm bytes for the vector
  // operations up to the next VLen (RVV vl, SVE predicate), on units with
  // partial vectors (aux 1: rem is a constant that every register of the unit
  // holds); isLaneOp() of vectors: size, if not 0, the first bytes that have a
  // value (what is above them is undefined); VLoad(addr, vl) and VStore(addr, v, vl) of vl lanes
  // (all of them on fixed width units), elements of size bytes (narrower
  // than the lanes: extended by sign, truncated; VC_WIDEN; VStore sign:
  // lane values fit unsigned [0, 2^(8*size) - 1]; VecUnit::packSat: sign and
  // noOvf saturate to the unsigned and signed range; f16 elements of
  // f32 lanes converted, VC_HALF); a VLoad with
  // aux 1 is first-faulting (units with ff): only its first lane faults, aux
  // 2 (VLoad, VStore) an address aligned to the vector size (narrower
  // elements on units without alignOpt: to their bytes);
  // VLoaded(vl) is the number of lanes the first-faulting loads since that
  // VLen all read (at least one, a prefix); VSplat(x) puts x into every
  // lane; compares of vectors give lane masks (all ones or zero) of the
  // operand type, VAll(m) is 1 when every lane of m is nonzero, VFirst(m)
  // the index of m's first
  // zero lane (only defined when there is one; on partial units, lanes are
  // the active ones, and without a zero lane VFirst is their number); imm
  // n > 0: of m's first n lanes only (vectors of VecUnit::entry bytes);
  // VLanes is the lanes of imm bytes of a whole vector (units with exact);
  // VRed(v, vl[, acc]) the reduction of v's vl lanes by the operation imm (Add,
  // Xor, Or, And, FAdd, FMin, FMax) into a word or float, modulo the lanes' width (units
  // with VC_RED; aux 1: exact wider sum; aux 2: ordered float sum onto acc,
  // units with VC_OREDF)
  // aux 1: an Add of the lanes zero-extended, exact); VLen of a constant of
  // at least 2^17 is all the lanes;
  // VDot(a, b) the sum of the products of a's and b's lanes in the float
  // lane type, in any order and, on units that say so, approximate (VC_DOT);
  // VIota(x, vl) has x + j in lane j, modulo the lanes' width (VC_IOTA);
  // VLoad aux 3 reads the aligned vector containing addr (units with
  // realign); VRealign(lo, hi, c) is the vector at address a from hi, the
  // aligned one of a + bytes - 1, and lo, that of a (unused if a is aligned),
  // by c = VAlignCtl(a) (or of an address congruent modulo the vector size);
  // VUnpack(v) imm j (units with unpack or widen): the lanes of ty from part j of v's
  // narrower elements of size bytes in memory order, extended by sign;
  // VPerm(a, c[, o]) (units with perm): in each block of perm bytes, byte k
  // in memory order is a's byte c[k] of that block, 0 where c[k] >= 0x80
  // (written 0x80 + perm: a zero second operand gives it too), or'ed with
  // o's; VLoad aux 4 reads block j of perm bytes at addr + j * imm,
  // VStore aux 4 writes the first size bytes of block j there
  VLen,
  VLoad,
  VStore,
  VSplat,
  VAll,
  VFirst,
  VLoaded,
  VLanes,
  VRed,
  VDot,
  VIota,
  VAlignCtl,
  VRealign,
  VUnpack,
  VPerm,
  // VNarrow(a, b) (VC_NARROW): narrows two integer vectors of 2 * S byte
  // lanes into one of S byte lanes (a low half, b high half). aux 1 or 2
  // means the lanes fit signed or unsigned 8 * S bits respectively, or
  // saturate to them (VecUnit::packSat).
  VNarrow,
  // VZip(a, b) (VecUnit::zip), within each 16 bytes: imm 0 and 1 interleave
  // the lanes of their low and high halves, 2 and 3 are their even and odd
  // lanes (a's in the low half), all in memory order
  VZip,
  // VDotB(v0[, v1], coeff): weighted byte dot-product of interleaved
  // structures of imm (2 or 4) bytes into i16 lanes; aux 0: v unsigned, coeff
  // signed; aux 1: coeff unsigned, v signed (biased by 0x80); aux 2: both unsigned.
  // In i32 lanes VDotB(a[, b], c): the signed 16-bit products lo(a) * lo(c) + lo(b) * hi(c),
  // the high half of c 0 without b
  VDotB,
  VReverse,  // reverse all lanes of a full fixed-width vector
  VExtract,  // element imm of the vector viewed as size-byte lanes: a word, zero extended, or a float (VecUnit::lanes);
             // on partial units (v, vl), under the length v was stored with
  // VPack(a, b) (units with slp): lane 0 = a, lane 1 = b (2-wide SLP);
  // VSwap(v): swaps the halves of a 16-byte vector;
  // VMach(a[, b, c, d]): the target's instruction imm (x86: XMach) of vectors, without
  // effects, its result one or a word, as may be its operands (of 32 bits without bit 12); imm 0: a's bytes as lanes of another type
  // VMachMem(p[, ...]): the same of an instruction that reads or writes memory at p.
  // The last imm >> 62 operands are constants (machConsts), the instruction's immediates
  VPack,
  VMach,
  VMachMem,
  VSwap,
  // Prefetch(addr): a hint to load the line at addr (imm 1: for a store);
  // it never faults
  Prefetch,
  // interleaved structures of imm fields of size bytes, one per lane (units
  // with seg): VLoad with imm >= 2 reads them, VField(s) imm k is field k
  // of that load extended into the lanes by sign; VStore(addr, f0 .. f(imm-1),
  // vl) writes them
  VField,
  // BuildError(x): an error (message string imm) where x is a constant
  // after the optimizations; removed before the generic expansion
  BuildError,
  // the stack pointer, and an address in the code of the function they are
  // in (in the same frame state): where an unwinder starts
  Sp,
  Pc,
  // IA-64: ar.bsp of the function's register stack frame after flushrs, its
  // callers' frames in memory (SPARC: flushw, 0); a function with it keeps
  // its frame (not inlined)
  Bsp,
  // the scope of slot imm's variable ends (-O1): its bytes are dead until
  // its address is used again; stack slot coloring removes the markers
  SlotEnd,
  // a + b plus the carry out of the Add s, a - b minus the borrow of the Sub
  // s (args a, b, s; FT_CARRY): formed after the optimizations, directly
  // after s, which sets the flags they read (comp/expand.cc)
  AddC,
  SubC,
  // bulk memory operations: MemCopy(dst, src, len) non-overlapping copy,
  // MemSet(dst, val, len) byte fill
  MemCopy,
  MemSet,
  // inline assembly (M.asms[imm]): raw machine bytes with explicit register
  // inputs (args), outputs (result + CallRes), and clobbers
  Asm,
  UAvg,           // unsigned rounded average of byte or halfword lanes, (a + b + 1) >> 1
  Fp,             // as Sp, the frame pointer of a target that bases CFAs on it (IRModule::framePtr: RISC-V s0)
  AtomicRmw,      // args[0]=ptr, args[1]=val; size=1|2|4|8 (narrower than the word: the bits above undefined), imm=AtomicOp (AO_FENCE: its Fence from bit 8 on)
  AtomicCmpXchg,  // args[0]=ptr, args[1]=expected, args[2]=desired; size=1|2|4|8, the result as AtomicRmw's
  VaStack,        // where va_arg reads: the stack arguments + imm (VaDesc)
  VaSaved,        // the area of the saved register arguments + imm
  Alloca,         // args[0]=byte count (IT_W), returns 16-byte-aligned stack pointer (IT_W)
  StackSave,      // returns current stack pointer (IT_W)
  StackRestore,   // args[0]=saved stack pointer (IT_W), restores SP
  UAbd,           // unsigned absolute difference of integer lanes, |a - b| (VecUnit::abd)
  // VAccW(acc, v[, b]): acc plus v's byte lanes (or their absolute differences
  // from b's), each of acc's wider lanes a group of them, modulo its width (VecUnit::accw);
  // of halfword lanes: the signed products v * b (VecUnit::dotw)
  VAccW,
  // VMask(v): extracts one sign bit per vector lane into the low N bits of IT_W,
  // the first lane's the lowest, with imm 1 the last lane's
  VMask,
  // C++ Itanium exception handling landing-pad register reads (exception pointer, selector)
  EhPtr,
  EhSel,
  // the compare of two word pairs (ah:al) < (bh:bl) by the borrow chain of a -
  // b (args al, bl, ah, bh; sign: signed, FT_CARRY_SIGN; imm 1: its negation
  // >=; FT_CARRY): formed after the optimizations (comp/expand.cc)
  LtC,
  // GC safepoint / deopt stackmap: side-effecting void op keeping args live
  // without forcing them to memory; records phys-reg / stack-slot locations at PC
  Safepoint,
  // First-class patchable direct jump to fallback tgt[0] with user tag in aux;
  // x86-64: 5-byte E9 rel32, ARM64: 4-byte b imm26; recorded in Obj::patchSites
  PatchJmp,
  // Implicit-trap load/store (same size/sign/ty as Load/Store) with fault handler
  // Block* in tgt[0]; records TrapSite{faultOff, handlerOff} in Obj::trapTable
  LoadTrap,
  StoreTrap,
  // Fixed-128-bit vector operations for guest SSE2/MMX lowering:
  // VShuffle(v): 32-bit lane permute with imm8 (x86-64: pshufd)
  // VByteShiftL(v) / VByteShiftR(v): 128-bit byte shift with imm8 (x86-64: pslldq / psrldq)
  // VInsertLane(v, s): insert scalar s into lane imm of width size (4/8 bytes; default laneBytes(ty))
  VShuffle,
  VByteShiftL,
  VByteShiftR,
  VInsertLane,
  RetAddr,  // where the function returns to
  COUNT,
};

// Ret imm: 1 a missing return (an error), RET_NEVER after a call that does
// not return (throw): without values, cold, kept by the inliner
const i64 RET_NEVER = 2;
// Call/CallInd aux: guaranteed sibling tail-call hint (caller guarantees no local slot escapes)
const u32 CALL_TAIL = 1;

// IT_W is the integer/pointer word of the target, IT_I64 a 64-bit integer on
// targets of narrower words and IT_I32 a 32-bit one on 16-bit targets, which
// legalization splits into words; floats keep their width
enum IType : u8 {
  IT_VOID,
  IT_W,
  IT_I64,
  IT_I32,
  IT_F16,
  IT_F32,
  IT_F64,
  IT_F128,
  // vectors of a target's vector unit, fixed width or scalable (RVV, SVE):
  // lanes of 8 to 64-bit integers, f32, f64, f16
  IT_V8,
  IT_V16,
  IT_V32,
  IT_V64,
  IT_VF32,
  IT_VF64,
  IT_VF16,
};
// floating-point formats: IEEE 754's, the 80 bits of the x87 and of the 68881
// (whose exponent 0 scales one bit lower), and IBM's sum of two doubles
enum RealFmt : u8 { RF_16,
                    RF_32,
                    RF_64,
                    RF_X87,
                    RF_M68K,
                    RF_QUAD,
                    RF_IBM };
constexpr u32 VEC_TYPES = IT_VF16 - IT_V8 + 1;  // IT_V8 .. IT_VF16
const u32 MAX_ALIGN = 1u << 28;                 // of a variable
inline bool isFloatTy(u8 t) { return t >= IT_F16 && t <= IT_F128; }
inline bool isWideTy(u8 t) { return t == IT_I64 || t == IT_I32; }
inline bool isVecTy(u8 t) { return t >= IT_V8; }
inline bool isVecFloat(u8 t) { return t >= IT_VF32; }
inline u32 laneBytes(u8 t) { return t == IT_V8 ? 1 : t == IT_V16 || t == IT_VF16 ? 2
                                                 : t == IT_V32 || t == IT_VF32   ? 4
                                                                                 : 8; }
// the scalar type of one lane
inline u8 laneTy(u8 t) { return t == IT_VF16 ? (u8)IT_F16 : t == IT_VF32 ? (u8)IT_F32
                                                        : t == IT_VF64   ? (u8)IT_F64
                                                                         : (u8)IT_W; }
inline u32 floatBits(u8 t) { return t == IT_F16 ? 16 : t == IT_F32 ? 32
                                                   : t == IT_F64   ? 64
                                                                   : 128; }
// the float type of a width
inline u8 floatTy(u32 bits) { return bits == 16 ? IT_F16 : bits == 32 ? IT_F32
                                                       : bits == 64   ? IT_F64
                                                                      : IT_F128; }
// arithmetic of each lane for itself
inline bool isLaneOp(Op op) {
  switch (op) {
  case Op::FMA:
  case Op::FAdd:
  case Op::FSub:
  case Op::FMul:
  case Op::FDiv:
  case Op::FSqrt:
  case Op::FMin:
  case Op::FMax:
  case Op::Add:
  case Op::Sub:
  case Op::Mul:
  case Op::And:
  case Op::Or:
  case Op::Xor:
  case Op::Shl:
  case Op::ShrL:
  case Op::ShrA: return true;
  default: return false;
  }
}
// type-based alias analysis (Diwan, McKinley and Moss, PLDI 1998): the
// class of a load's or store's source type; a load of another class never
// reads what a store wrote, TC_ANY (bytes, unions, copies, unknown) overlaps
// all. A store gives its memory its type (C11 6.5p6), so two stores, and a
// load before a store, keep their order whatever their classes
enum TypeClass : u8 { TC_ANY = 0,
                      TC_INT = 1,     // + log2 of the width in bytes: integers, pointers
                      TC_FLOAT = 16,  // + log2 of the width in bytes
                      TC_RO = 32 };   // read-only memory (vtables, rodata): never aliases stores

struct Block;

inline bool hasTgt(Op op) {
  return op == Op::Br || op == Op::CondBr || op == Op::CountBr || op == Op::PatchJmp || op == Op::LoadTrap || op == Op::StoreTrap;
}

inline u8 tgtCount(Op op) {
  return op == Op::CondBr || op == Op::CountBr ? 2 : hasTgt(op) ? 1
                                                                : 0;
}

struct Inst {
  Op op;
  u8 ty = IT_W;
  u8 size = 0;
  bool sign = false;
  bool dead = false;
  bool vol = false;  // Load, Store: volatile, kept as written and ordered with all memory accesses; Call, CallInd: of a noexcept function, an exception ends the program
  bool ptr = false;  // Eq, Ne: of pointers; Syscall: of the library function imm (IRModule::imports); Add: inbounds pointer offset, with noOvf the pointer extended from ptrBits; DivS, DivU: exact (a pointer difference); VLoad, VStore: alias-guarded loop (distinct bases disjoint across copies)
  u8 tc = TC_ANY;    // Load, Store: TypeClass of the source access; Arg: 1 a pointer, 2 one declared restrict
  u32 id = 0;
  u8 lowBits = 0;    // -O1: users read only this many low bits, 0 if unknown
  u8 zeroAbove = 0;  // -O1: the bits from this one up are zero, 0 if unknown
  u8 signBits = 0;   // -O1: the value is the sign extension of this many low bits, 0 if unknown
  bool touched : 1;  // changed since Opt::simplify() looked at it
  bool noOvf : 1;    // DivS, RemS: not of the least 32-bit value by -1; SExt: its operand is its own extension (lowering); VStore: saturates; only for evalConst, of imm bits: Add, Sub, Mul signed, shifts by less; Shl, ShrL, ShrA: the count is below 32
  bool guess : 1;    // Load, Store, VLoad, VStore: a loop pass's copy for a step the source may not reach: no warnings; FAdd, FSub: of a loop's sum, in any order (splitSums)
  Block* bb = nullptr;
  SmallVec<Inst*, 2> args;
  union {
    Block* tgt[2] = {nullptr, nullptr};
    i64 imm;
    Inst* fwd;  // replacement of a removed phi (never a terminator)
  };
  SmallVec<Inst*, 1> users;
  u32 aux = 0;  // after legalization: Arg word k + 1 (low first), Call 1 = result in words
  Loc loc;      // source statement, for debug line tables
  Inst() : touched(true), noOvf(false), guess(false) {}
};
static_assert(offsetof(Inst, args) + sizeof(Inst::args) <= 64, "Inst hot fields exceed 1 cache line");
static_assert(sizeof(Inst) <= 112, "Inst size");
bool hasRealUser(const Inst* i);
// an extension from at least the low bits of its operand (bits 0: unknown)
inline bool keepsBits(const Inst* i, u32 bits) {
  return bits && (i->op == Op::SExt || i->op == Op::ZExt) && i->imm >= bits && i->args[0]->ty == IT_W;
}
Inst* irSoleUser(const Inst* i);
u32 irRealUsers(const Inst* i, u32 limit = ~0u);
void irCopyMeta(Inst* dst, const Inst* src);
u32 irAccessBytes(const Inst* i);
// the lanes vector length vl stands for on every unit, or 0
u32 knownLanes(const Inst* vl);
// a block's phis come first; ids are below IRFunc::nextId

struct Block {
  u32 id = 0;
  u32 visit = 0;
  Vec<Inst*> insts;
  SmallVec<Block*, 2> preds, succs;
  // SSA construction state
  bool sealed = false;
  bool reachable = false;
  bool rem : 1;      // a remainder loop's block (vector, unrolled loops): not unrolled
  bool called : 1;   // a call of several blocks was inlined here (the call heuristic)
  bool isDeopt : 1;  // cold speculative deoptimization exit (Ret without side effects)
  bool rare : 1;     // has not run so far, as the program that runs knows
  bool isEhPad = false;
  u16 ehPadIdx = 0;  // 1-based index into IRFunc::ehPads, 0 = none
  u16 ehAction = 0;  // 1-based index into IRFunc::ehActions, 0 = cleanup only
  Block() : rem(false), called(false), isDeopt(false), rare(false) {}
  Inst* term() const {
    if (!insts.n)
      return nullptr;
    Inst* t = insts.p[insts.n - 1];
    Op o = t->op;
    return o == Op::Br || o == Op::CondBr || o == Op::Ret || o == Op::Switch || o == Op::JumpTable || o == Op::CountBr || o == Op::PatchJmp ? t : nullptr;
  }
};
static_assert(sizeof(Block) <= 96, "Block size");

struct BlockWeight {
  Block* b;
  u32 off, len;
};

// debug descriptions from the frontend, only with -g
struct DbgMember {
  Sym name;
  u32 type;
  u64 off;       // of enumerators the value
  u32 bits = 0;  // of a bit-field, off is its first bit then
};
struct DbgType {
  static constexpr bool relocatable = true;
  static constexpr bool zeroInit = true;
  // Function: a subroutine type, result elem (when count is 1), the
  // parameters' types in members; Struct, Union: count 1 if only declared
  enum Kind : u8 { Base,
                   Pointer,
                   Array,
                   Struct,
                   Union,
                   Enum,
                   Volatile,
                   Function } kind = Base;
  u8 encoding = 0;  // DW_ATE_*
  u32 size = 0;
  Sym name = 0;
  u32 elem = 0;  // element type index for pointers and arrays, the qualified type
  u64 count = 0;
  Vec<DbgMember> members;
};
struct DbgVar {
  Sym name = 0;
  u32 type = 0;  // DbgType index
  Loc loc;
  bool param = false;
  i32 slot = -1;  // stack slot of variables in memory
  u32 site = 0;   // the inline site the variable belongs to, 0 for the function's own
};

// a call that was inlined: the callee, the call's position, the enclosing site
struct InlineSite {
  u32 callee;
  Loc call;
  u32 parent;
};

struct Slot {
  u32 size, align;
};

// where an argument or result word goes in the C calling convention
// (comp/abi.cc): the reg-th argument or result register of its class
// (float with fp), or the stack argument area at off (single, 4 bytes:
// a float member of an aggregate's memory image; byte: one byte, an odd
// size's last on the AVR stack); ptr: a pointer result (m68k returns those
// in a0 as well)
struct ArgLoc {
  bool stack = false;
  bool fp = false, single = false, ptr = false, byte = false;
  bool high = false;  // the upper 64 bits of a 128-bit float register, an integer word like the lower
  u8 vec = 0;         // the bytes of a vector
  u16 reg = 0;
  i32 off = 0;
};
// a signature's locations of the parameter words (locFirst[k] is the
// first of Arg k), the result words, the stack argument bytes, those the
// callee removes (i386: the hidden result pointer)
struct CallSig {
  static constexpr bool relocatable = true;
  static constexpr bool zeroInit = true;
  Vec<ArgLoc> locs, rets;
  Vec<u32> locFirst;
  Vec<u8> retTy;  // return piece types before legalization
  // the low bits of each argument the callee reads (0 all) and of the first
  // result a caller reads: it extends them itself
  Vec<u8> argBits;
  u8 retBits = 0;
  u32 argStack = 0;
  u32 pop = 0;
  u32 named = 0;        // i386 Windows: the bytes of the parameters in a stdcall name
  u8 ngr = 0, nfr = 0;  // argument registers used up by the parameters (va_start)
  bool variadic = false;
  u8 cc = 0;  // 0: inherit IRModule::cc; otherwise explicit CallConv (e.g. CC_JIT)
};
inline bool operator==(const ArgLoc& a, const ArgLoc& b) {
  return a.stack == b.stack && a.fp == b.fp && a.single == b.single && a.ptr == b.ptr && a.byte == b.byte && a.high == b.high && a.vec == b.vec &&
         a.reg == b.reg && a.off == b.off;
}
inline bool operator!=(const ArgLoc& a, const ArgLoc& b) { return !(a == b); }
bool sameCallSig(const CallSig& a, const CallSig& b);
inline void copyCallSig(CallSig& d, const CallSig& s) {
  for (ArgLoc x : s.locs)
    d.locs.push(x);
  for (ArgLoc x : s.rets)
    d.rets.push(x);
  for (u32 x : s.locFirst)
    d.locFirst.push(x);
  for (u8 x : s.retTy)
    d.retTy.push(x);
  for (u8 x : s.argBits)
    d.argBits.push(x);
  d.retBits = s.retBits;
  d.argStack = s.argStack;
  d.named = s.named;
  d.pop = s.pop;
  d.ngr = s.ngr;
  d.nfr = s.nfr;
  d.variadic = s.variadic;
  d.cc = s.cc;
}
enum CallConv : u8 { CC_SYSV_X64,
                     CC_AAPCS64,
                     CC_LP64D,
                     CC_ELFV2,
                     CC_PPC32,
                     CC_IA64,
                     CC_AAPCS32,
                     CC_ALPHA,
                     CC_O32,
                     CC_N64,
                     CC_SPARC32,
                     CC_SPARC64,
                     CC_M68K,
                     CC_PA32,
                     CC_SH4,
                     CC_I860,
                     CC_PA64,
                     CC_AVR,
                     CC_I386,
                     CC_BFIN,
                     CC_BPF,
                     CC_MS_X64,
                     CC_ILP32D,
                     CC_ILP32F,
                     CC_ILP32,
                     CC_AVR32,
                     CC_JIT };
// conventions with registers or places of their own for vectors
inline bool passesVectors(u8 cc) {
  return cc == CC_SYSV_X64 || cc == CC_MS_X64 || cc == CC_AAPCS64 || cc == CC_AAPCS32 || cc == CC_ELFV2 || cc == CC_LP64D || (cc >= CC_ILP32D && cc <= CC_ILP32) || cc == CC_I386;
}

struct FuncArena {
  Slab<Inst, 32, 512> insts;
  Slab<Block, 16, 256> blocks;
  void reset() {
    insts.reset();
    blocks.reset();
  }
  template <class T, class... A>
  T* make(A&&... a) {
    if constexpr (std::is_same<T, Inst>::value)
      return insts.make(std::forward<A>(a)...);
    else {
      static_assert(std::is_same<T, Block>::value, "FuncArena only allocates Inst and Block");
      return blocks.make(std::forward<A>(a)...);
    }
  }
};

struct IRFunc {
  Sym name = 0;
  Sym section = 0;
  Loc loc;
  u32 index = 0;
  u32 nparams = 0;
  bool retVal = false;
  u8 retTy = IT_VOID;
  Vec<u8> paramTy;
  Vec<u8> noCapture;    // by direct argument: unknown (0), local (1) or may escape (2)
  CallSig abi;          // calling convention
  Vec<DbgVar> dbgVars;  // by frontend variable id
  i32 dbgRet = -1;      // DbgType of the result
  Vec<Block*> blocks;
  Vec<Slot> slots;
  FuncArena A;  // owns this function's Inst and Block nodes
  u32 nextId = 0;
  // ids given to instructions that are no debug markers: what renumbering
  // and the caches go by (-g must not change the code)
  u32 realIds = 0;
  // instructions made that may write objects (calls, system calls, asm,
  // memory operations) or are their addresses (slots, globals): memoryAt's index
  u32 writerGen = 0;
  // irCleanup's state at its end: the IR epoch, CFG epoch, blocks and realIds
  u64 cfgEpoch = 1, cleanCfgEpoch = 0;
  u64 cleanEpoch = 0, cleanDbg = 0;
  u32 cleanBlocks = 0, cleanNext = 0;
  bool cleanCyclic = false;
  // cached reverse postorder, keyed by cfgEpoch and blocks.n
  Vec<Block*> rpo;
  u64 rpoEpoch = 0;
  u32 rpoBlocks = 0;
  // cached dominator tree, keyed by cfgEpoch and blocks.n
  Vec<i32> domOrder, domIdom;
  Vec<u32> domIn, domOut;
  u64 domEpoch = 0;
  u32 domBlocks = 0;
  bool domTree = false;
  // dereferences and the null checks they make late, from lowering
  Vec<Pair<Loc, Loc>> nullChecks;
  // -O1 layout: each block's successor edge frequencies (flat in edgeWeights)
  Vec<BlockWeight> blockWeights;
  Vec<double> edgeWeights;
  bool inlineHint = false;
  bool softInline = false;    // the hint only enlarges the budget (C's inline)
  bool alwaysInline = false;  // at -O0 too (C's attribute)
  bool noinline = false;
  i8 contract = -1;          // per-function FP contraction: -1 inherit M.contract, 0 off, 1 on
  bool exported = false;     // pub (and main): a global symbol, a root of objects
  bool weak = false;         // STB_WEAK linkage
  bool replaceable = false;  // Func::replaceable: a root, its uses in this object are of an external one
  Sym alias = 0;             // Func::alias
  bool undef = false;        // Func::undef
  i32 text = -1;             // no blocks, but this code of IRModule::texts, at textOff
  u32 textOff = 0, textSize = 0;
  bool imported = false;          // no body here: another object's or library's
  bool dropped = false;           // nothing reaches it and the program has no body for it: no new calls
  bool cConv = false;             // 'fn cdecl': the C convention where the default is another
  bool sret = false;              // the result through memory, the first argument its address
  bool variadic = false;          // C function defined with '...'
  bool isConst = false;           // __attribute__((const)): no memory read/write or side effects
  bool isPure = false;            // __attribute__((pure)): no memory write or side effects
  bool nothrow = false;           // Func::nothrow
  bool returnsTwice = false;      // calls setjmp or the like: what lives at the call keeps its stack slot
  bool hasAlloca = false;         // dynamic stack allocation (Op::Alloca): forces a frame pointer
  bool hasEh = false;             // C++ exception handling landing pads / LSDA
  bool hasTraps = false;          // contains Op::LoadTrap / Op::StoreTrap with implicit trap handlers
  bool cold = false;              // cold/outlined/rarely-executed function (placed at end of .text)
  u64 pgoEntry = 0;               // PGO: profiled entry execution count (0 if unprofiled or never entered)
  Vec<u64> pgoCounts;             // PGO: per-block execution counts indexed by Block::id (empty if unprofiled)
  Vec<InlineSite> sites;          // Loc::site - 1
  Vec<Block*> ehPads;             // landing-pad blocks referenced by Block::ehPadIdx (1-based)
  Vec<i32> ehTypes;               // global indices of _ZTI... typeinfo symbols (1-based in ehActions)
  Vec<Pair<i32, i32>> ehActions;  // (ttypeFilter: >0 1-based ehTypes, 0 catch-all, -1 cleanup; next: 1-based or 0)
  struct CallDeopt {
    Inst* call;
    Block* pre;
    Block* post;
  };
  Vec<CallDeopt> callDeopts;  // (Call, pre-deopt, post-deopt) for interprocedural deopt promotion
  const CallDeopt* callDeoptEntry(const Inst* c) const {
    for (const auto& p : callDeopts)
      if (p.call == c)
        return &p;
    return nullptr;
  }
  Block* callDeoptOf(const Inst* c) const {
    const CallDeopt* p = callDeoptEntry(c);
    return p ? p->pre : nullptr;
  }

  ~IRFunc();
  static const Loc zeroLoc;
  Inst* newInst(Op op, u8 ty = IT_W, Block* bb = nullptr, const Loc& loc = zeroLoc);
  Inst* newInst(Op op, u8 ty, Block* bb, const Loc& loc, Inst* a);
  Inst* newInst(Op op, u8 ty, Block* bb, const Loc& loc, Inst* a, Inst* b);
  Inst* newInst(Op op, u8 ty, Block* bb, const Loc& loc, Inst* a, Inst* b, Inst* c);
  Inst* newConst(i64 v, u8 ty = IT_W, Block* bb = nullptr, const Loc& loc = zeroLoc);
  Inst* emitAt(Block* bb, u32 pos, Op op, u8 ty = IT_W, const Loc& loc = zeroLoc);
  Inst* emitAt(Block* bb, u32 pos, Op op, u8 ty, const Loc& loc, Inst* a);
  Inst* emitAt(Block* bb, u32 pos, Op op, u8 ty, const Loc& loc, Inst* a, Inst* b);
  Inst* emitAt(Block* bb, u32 pos, Op op, u8 ty, const Loc& loc, Inst* a, Inst* b, Inst* c);
  Inst* emitEnd(Block* bb, Op op, u8 ty = IT_W, const Loc& loc = zeroLoc);
  Inst* emitEnd(Block* bb, Op op, u8 ty, const Loc& loc, Inst* a);
  Inst* emitEnd(Block* bb, Op op, u8 ty, const Loc& loc, Inst* a, Inst* b);
  Inst* emitEnd(Block* bb, Op op, u8 ty, const Loc& loc, Inst* a, Inst* b, Inst* c);
  Inst* emitConstAt(Block* bb, u32 pos, i64 v, u8 ty = IT_W, const Loc& loc = zeroLoc);
  Inst* emitConstEnd(Block* bb, i64 v, u8 ty = IT_W, const Loc& loc = zeroLoc);
  // like: the block whose landing pad covers the new one too (a copy or part of
  // it, a block on its edge); null: none
  Block* newBlock(const Block* like, bool sealed = true, bool push = true);
  // the landing pad that covers b, if any
  Block* padOf(const Block* b) const { return b->ehPadIdx ? ehPads[b->ehPadIdx - 1] : nullptr; }
};

// read-only (string literals, const), initialized writable, or zeroed (bss:
// size bytes, no data); user globals are exported from objects
// an address in a global's data: of function or global index, plus addend
struct GlobalRef {
  u32 off;
  bool func;
  u32 index;
  i64 addend;
};
// RELRO: read-only data holding addresses (relocated, .data.rel.ro in objects);
// NONE: left out of a program, nothing refers to it
struct Global {
  static constexpr bool relocatable = true;
  enum Sect : u8 { RODATA,
                   DATA,
                   BSS,
                   RELRO,
                   TDATA,
                   TBSS,
                   NONE,
                   TLV,      // Mach-O: the descriptor of a thread-local variable, refs[0]
                   INITS };  // Mach-O and COFF objects: the function that runs the constructors
  Sym name = 0;
  Sym section = 0;
  Vec<u8> data;
  Vec<GlobalRef> refs;
  u32 align = 1;
  u8 sect = RODATA;
  u64 size = 0;
  bool exported = false;
  bool weak = false;
  bool keep = false;    // Var::keep
  bool hidden = false;  // Var::hidden
  bool undef = false;   // defined by another object
  bool near = false;    // in the window around gp (ObjTarget::gpWindow)
  bool tls = false;     // thread-local storage (.tdata / .tbss)
};
struct DbgGlobal {
  Sym name;
  u32 type;
  Loc loc;
  u32 global;
  u8 constSize = 0;  // a named constant: its value's bytes, for data left out
  u64 value = 0;
};

// how the calling convention passes integers narrower than a word: upper
// bits unspecified (x86-64, AArch64), extended by type like rivr keeps them
// (PowerPC), or by type but 32-bit values sign-extended (RV64)
// target features; the generic expansion (comp/expand.cc) replaces what a
// target lacks
enum Feature : u64 {
  FT_MUL = 1ull << 0,         // word multiplication
  FT_DIV = 1ull << 1,         // word division and remainder
  FT_ROT32 = 1ull << 2,       // 32-bit rotates
  FT_ROT64 = 1ull << 3,       // 64-bit rotates of 64-bit words
  FT_BSWAP = 1ull << 4,       // byte reversal of 16 and 32 bits and words in registers
  FT_BSWAP_MEM = 1ull << 5,   // byte-reversed loads and stores (Bswap of a load, stored Bswap)
  FT_MISALIGNED = 1ull << 6,  // wide loads and stores at any address
  FT_VEC = 1ull << 7,         // scalable vectors, the loop vectorizer targets them
  FT_SELECT = 1ull << 8,      // word selects (cmov, csel, isel)
  FT_FSQRT = 1ull << 9,       // float square root
  FT_FMA = 1ull << 10,        // fused multiply-add
  FT_FMINMAX = 1ull << 11,    // FMin and FMax (fminmaxModes bits; else expanded)
  FT_FMOVE = 1ull << 12,      // Bitcast between integer and float registers (else through memory)
  FT_CMP32 = 1ull << 13,      // compares of the low 32 bits of 64-bit words (imm 32)
  FT_INDEXED = 1ull << 14,    // loads and stores at base + (index << scale)
  FT_CLOOP = 1ull << 15,      // a loop count register (CountSet, CountBr)
  FT_PREFETCH = 1ull << 16,   // Prefetch of address streams in loops
  FT_CLZ = 1ull << 17,        // leading zero counts (Clz)
  FT_DIV32 = 1ull << 18,      // division of the low 32 bits of 64-bit words (imm 32), with FT_DIV
  FT_FROUND = 1ull << 19,     // FRound in all modes, f32 and f64
  FT_F16 = 1ull << 20,        // IEEE binary16 arithmetic (RISC-V Zfh, ARMv8.2 FP16), with FT_F16CVT
  FT_F16CVT = 1ull << 21,     // binary16 in float registers: loads, stores, moves, conversions
  FT_MADD = 1ull << 22,       // multiply-adds that may round the product, for contraction (MIPS IV)
  FT_CARRY = 1ull << 23,      // add with carry, subtract with borrow (AddC, SubC, LtC)
  // products by multiply steps, one per multiplier bit (SPARC V7 mulscc):
  // without FT_MUL, high products and those by constants stay inline
  FT_MULSTEP = 1ull << 24,
  // 64-bit products, quotients and remainders of word pairs: legalization's
  // calls of __muldi3, __udivdi3, __divdi3, __umoddi3, __moddi3 the backend
  // selects inline (SPARC V8+ mulx, udivx, sdivx)
  FT_MULDIV64 = 1ull << 25,
  FT_FMAF = 1ull << 26,  // fused multiply-add of f32 only (SH-4 fmac)
  // conversions between floats and integers of two words (IToF of a pair,
  // FToI halves), kept by legalization (i386's x87)
  FT_FCVT64 = 1ull << 27,
  FT_UADDSAT = 1ull << 28,  // scalar unsigned saturating add (UAddSat)
  FT_ABS = 1ull << 29,      // scalar integer absolute value (Abs)
  FT_MINMAX = 1ull << 30,   // scalar integer min and max (SMin, SMax, UMin, UMax)
  // float division instructions, not optional: without them (IA-64) the
  // target's helpers divide
  FT_FDIV = 1ull << 31,
  // with FT_DIV: the divide gives the remainder itself (x86 edx, MIPS hi,
  // RISC-V rem), not by a product and difference after it
  FT_REM = 1ull << 32,
  FT_CRC32C = 1ull << 33,   // hardware CRC-32C (x86 SSE4.2 crc32, ARMv8 crc32c*)
  FT_CRC32 = 1ull << 34,    // hardware IEEE CRC-32 (ARMv8 crc32*)
  FT_CTZ = 1ull << 35,      // trailing zero counts (Ctz)
  FT_POPCNT = 1ull << 36,   // population counts (Popcnt)
  FT_BITREV = 1ull << 37,   // bit reversal (BitRev)
  FT_CLMUL = 1ull << 38,    // carry-less multiplication (Clmul, ClmulH)
  FT_MULHS = 1ull << 39,    // signed high-word multiply (MulHS)
  FT_FSELECT = 1ull << 40,  // hardware scalar float select (Select of f32/f64)
  FT_REP_MEM = 1ull << 41,  // x86 rep movs* / rep stos* / repne scasb
  FT_ERMS = 1ull << 42,     // x86 Enhanced REP MOVSB/STOSB
  FT_FSRM = 1ull << 43,     // x86 Fast Short REP MOVSB/STOSB
  FT_ANDN = 1ull << 45,     // and with a complement (And of a Not)
  // AtomicRmw and AtomicCmpXchg of words in the backend; without it or FT_CAS
  // calls of helpers (__atomic_fetch_add_4, __sync_val_compare_and_swap_4, ...)
  FT_ATOMIC = 1ull << 46,
  FT_CAS = 1ull << 47,            // of the atomics only AtomicCmpXchg (and fences): the others by a loop of it
  FT_ATOMIC_NARROW = 1ull << 48,  // AtomicRmw and AtomicCmpXchg of 1 and 2 bytes in the backend (else a word's loop)
  FT_ATOMIC_CALLS = 1ull << 49,   // word atomics by the target's own runtime helpers (helpers())
  FT_COUNT32 = 1ull << 50,        // Clz, Ctz and Popcnt of the low 32 bits of 64-bit words (imm 32)
  FT_CLZNZ = 1ull << 51,          // Clz and Ctz cost more where the operand may be zero (x86 bsr, Blackfin signbits)
  FT_ZBYTES = 1ull << 52,         // ZBytes (Alpha cmpbge)
  FT_UITOF = 1ull << 53,          // IToF of an unsigned word (else expanded)
  FT_UFTOI = 1ull << 54,          // FToI to an unsigned word (else expanded)
  FT_PREFETCH_OP = 1ull << 55,    // Prefetch written in the source (FT_PREFETCH: also made for loops)
  FT_FRINT = 1ull << 56,          // FRint
  FT_FIELD = 1ull << 57,          // a bit field of a word extracted and extended by one instruction
  FT_CARRY_SIGN = 1ull << 58,     // with FT_CARRY: LtC of signed pairs too (an overflow flag, or the target's own sequence)
  FT_ATOMIC_LIB = 1ull << 59,     // word atomics by calls of libatomic's functions; objects take the program's
  FT_LAST = FT_ATOMIC_LIB,
};
// a fused multiply-add instruction for float type ty
// atomic operations of words: the target's or its runtime helpers'
inline bool hasAtomics(u64 features) { return (features & (FT_ATOMIC | FT_CAS | FT_ATOMIC_CALLS | FT_ATOMIC_LIB)) != 0; }
inline bool hasFMA(u64 features, u8 ty) { return ty != IT_F128 && ((features & FT_FMA) || (ty == IT_F32 && (features & FT_FMAF))); }
// FRound modes: toward zero, down, up, to nearest with halves away from
// zero (C round), to nearest even (rint, nearbyint)
enum FRoundMode : u8 { FR_TRUNC,
                       FR_FLOOR,
                       FR_CEIL,
                       FR_ROUND,
                       FR_EVEN,
                       FR_COUNT };
// FMin/FMax modes (i->imm): ordered select (a < b ? a : b / a > b ? a : b),
// IEEE 754-2008 minNum/maxNum (prefers non-NaN; -0.0 < +0.0), and
// IEEE 754-2019 minimum/maximum (propagates NaN; -0.0 < +0.0)
enum FMinMaxMode : u8 { FMM_ORD,
                        FMM_NUM,
                        FMM_IEEE,
                        FMM_COUNT };
const char* featureName(u64 bit);

// limits of a count register (FT_CLOOP): counts tested as signed words
// (below 2^(w-1)), a count that does not survive calls (system calls and
// the runtime helpers of the generic expansion too), one decremented
// before its test (PowerPC's bdnz: CountSet takes the count plus one,
// which may wrap to 0 for 2^w), one indirect jumps use (PowerPC's ctr: no
// loops with a Switch), one that only counts at the loop's latch (a
// hardware loop's end: Blackfin's LSETUP)
enum CloopLimit : u8 { CL_SIGNED = 1,
                       CL_NOCALL = 2,
                       CL_DEC = 4,
                       CL_NOJUMP = 8,
                       CL_LATCH = 16 };

// lane operations of a vector unit, per lane type; of float lanes VC_CMP
// and VC_LT are FEq and FLt, FLe masks, VC_LOGIC the bit operations on
// them (masks, selects), VC_RED a fixed width unit's VRed of FAdd
enum VecCap : u32 {
  VC_ADD = 1u << 0,  // add, sub, neg
  VC_MUL = 1u << 1,
  VC_LOGIC = 1u << 2,  // and, or, xor, not
  VC_SHL = 1u << 3,
  VC_SHRL = 1u << 4,
  VC_SHRA = 1u << 5,  // by constants
  VC_ROT = 1u << 6,   // rotates by constants; without, shifts and or
  VC_FADD = 1u << 7,  // fadd, fsub, fneg
  VC_FMUL = 1u << 8,
  VC_FDIV = 1u << 9,
  VC_CMP = 1u << 10,  // eq lane masks and VAll, for early exit loops
  // loads of narrower integers extended into the lanes (VLoad size and
  // sign), stores of the lanes truncated to them (VStore size)
  VC_WIDEN = 1u << 11,
  VC_LT = 1u << 12,    // signed less-than lane masks
  VC_RED = 1u << 13,   // VRed: reductions of the active lanes
  VC_IOTA = 1u << 14,  // VIota (scalable units)
  VC_FMA = 1u << 15,   // FMA, fused multiply-add of float lanes
  // f32 lanes: f16 elements converted by VLoad and VStore of size 2
  VC_HALF = 1u << 16,
  VC_DOT = 1u << 17,   // VDot of float lanes
  VC_FMIN = 1u << 18,  // FMin, FMax of float lanes
  // float lanes: IToF from and FToI (signed) to integer lanes of their width
  VC_CVT = 1u << 19,
  // f32 lanes: FDiv and FSqrt by refined estimates, not correctly rounded
  // (IRModule::fast)
  VC_FAPPROX = 1u << 20,
  VC_USAT = 1u << 21,    // UAddSat of integer lanes
  VC_ABS = 1u << 22,     // Abs of integer lanes
  VC_SMIN = 1u << 23,    // SMin, SMax of integer lanes
  VC_UMIN = 1u << 24,    // UMin, UMax of integer lanes
  VC_NARROW = 1u << 25,  // VNarrow into these integer lanes from double-width lanes
  VC_LTU = 1u << 26,     // unsigned less-than lane masks
  VC_DOTB = 1u << 27,    // VDotB: byte dot-products into i16 lanes, i16 products into i32 lanes
  VC_FSQRT = 1u << 28,   // exact IEEE-754 FSqrt of float lanes
  VC_OREDF = 1u << 29,   // ordered IEEE-754 float sum reduction (VRed aux 2 with scalar acc)

  VC_FTOI = 1u << 30,     // signed truncation to integer lanes of the same width
  VC_EXTRACT = 1u << 31,  // VExtract to a word
};
const u32 VC_INT = VC_ADD | VC_LOGIC | VC_SHL | VC_SHRL | VC_SHRA;
const u32 VC_FLOAT = VC_FADD | VC_FMUL | VC_FDIV;

// a target's address modes, for the address induction variables and the
// instruction selection: by log2 of the access size (1 to 64 bytes) the
// index shifts (bit s: base + (index << s); with FT_INDEXED), whether a
// displacement goes with an index, the displacements without an extra
// instruction; update forms by log2 of the size (bits 0-3 loads, 4-7
// stores): post (the access at p, then p += c), pre (p += c, the access at
// p) for c in [updLo, updHi], where both are 0 post-increments and
// pre-decrements by the access size only (m68k, SH-4); postReg and preReg
// the same forms stepping by a register; fpIndex: only accesses of floats
// take an index (MIPS IV lwxc1, ldxc1, swxc1, sdxc1); fpStep: those of
// floats step by their size only, by no register (ARM's vldmia, vldmdb)
struct AddrModes {
  u8 shifts[7] = {};
  bool indexDisp = false, fpIndex = false, fpStep = false, noIntStoreIndex = false, memOps = false;
  i32 dispLo = -32768, dispHi = 32767;
  i32 fpDispLo = 0, fpDispHi = 0;  // float displacement range when narrower (0, 0: same)
  u8 post = 0, pre = 0, postReg = 0, preReg = 0;
  i16 updLo = 0, updHi = 0;
  u8 updShift = 0;       // steps also by updLo .. updHi << 1 .. updShift
  bool intStep = false;  // no update forms of float accesses
  u8 fpNoIndex = 0;      // float sizes (bit log2) without index forms
  u8 intRegs = 16;       // allocatable integer registers (pointers beside them)
  u8 fpRegs = 16;        // allocatable float registers (the x87 stack without others)
  u32 log2(u32 size) const {
    u32 k = 0;
    while (k + 1 < countof(shifts) && (1u << k) < size)
      k++;
    return k;
  }
  // every size takes the shifts s, with bySize also its own log2
  void index(u8 s, bool bySize = false) {
    for (u32 k = 0; k < countof(shifts); k++)
      shifts[k] = (u8)(s | (bySize ? 1u << k : 0));
  }
  u32 shiftsOf(u32 size) const { return shifts[log2(size)]; }
  // of a load or store of a value of type ty
  u32 shiftsOf(u32 size, u8 ty, bool store = false) const {
    if (isFloatTy(ty) ? fpNoIndex >> log2(size) & 1 : fpIndex || (store && noIntStoreIndex))
      return 0;
    return shifts[log2(size)];
  }
  bool dispFits(i64 d, bool fp = false) const {
    bool narrow = fp && (fpDispLo || fpDispHi);
    return d >= (narrow ? fpDispLo : dispLo) && d <= (narrow ? fpDispHi : dispHi);
  }
  // an update form of an access of size bytes stepping by c
  bool update(u32 size, bool store, i64 c, bool pre_, bool fp = false) const {
    u32 k = log2(size);
    if (k > 3 || (fp && intStep) || !((pre_ ? pre : post) >> (k + (store ? 4 : 0)) & 1))
      return false;
    if ((!updLo && !updHi) || (fp && fpStep))
      return c == (pre_ ? -(i64)size : (i64)size);
    for (u32 s = 0; s <= updShift; s++)
      if (!(c & ((1 << s) - 1)) && c >> s >= updLo && c >> s <= updHi)
        return c != 0;
    return false;
  }
  bool updateReg(u32 size, bool store, bool pre_, bool fp = false) const {
    u32 k = log2(size);
    return k <= 3 && !(fp && fpStep) && ((pre_ ? preReg : postReg) >> (k + (store ? 4 : 0)) & 1);
  }
};

// operations on 16 bytes that a unit's selection has (others: lowerVec16)
enum VecOwn16 : u16 { O16_ZIP = 1,        // VZip of all lanes and kinds
                      O16_PERM = 2,       // VPerm
                      O16_SHUFFLE = 4,    // VShuffle
                      O16_SHIFT = 8,      // VByteShiftL, VByteShiftR
                      O16_LANES = 16,     // VInsertLane and VExtract of 2 bytes and more
                      O16_MASK = 32,      // VMask but of 2-byte lanes
                      O16_FLOAT = 64,     // compares (also VAll of their masks), FMin and FMax of float lanes
                      O16_SELECT = 128,   // Select of lanes by a mask, Ne and FNe
                      O16_PITCH = 256 };  // VLoad and VStore aux 5, 8-byte halves a pitch apart

// a target's vector unit, for the loop vectorizer
struct VecUnit {
  u32 bytes = 0;             // vector size, 0 for scalable (lanes known at run time)
  u32 minBytes = 0;          // scalable: the bytes one vector register holds at least (the ISA's minimum)
  u8 fpBytes = 0;            // float vector size when wider than bytes (AVX without AVX2), 0 = bytes
  bool partial = false;      // VLen: a last vector of fewer lanes, no scalar remainder
  bool ff = false;           // first-faulting loads (VLoad aux 1, VLoaded)
  bool exact = false;        // VLen is min(rem, lanes) exactly (a step of whole vectors is VLanes)
  u32 regs = 0;              // vector registers for one loop's values
  u32 halfRegs = 0;          // those in functions with f16 elements, 0: the same
  u32 align = 0;             // vector accesses need this alignment, 0 for any
  bool alignOpt = false;     // align only for speed (CPU model): unaligned accesses work
  bool alignSearch = false;  // with align: search loops of aligned loads (VAll, VFirst)
  u32 caps[VEC_TYPES] = {};  // VecCap bits by type - IT_V8
  u8 seg = 0;                // structure loads and stores of 2 .. seg fields (VLoad imm, VField)
  bool segUsed = false;      // they read only the fields VField takes
  u8 lanes = 0;              // VExtract of the words and floats in the first bytes of a vector
  bool ownLanes = false;     // of its own lanes only
  bool splatLane = false;    // VSplat of an f32 VExtract is no dearer than of a loaded f32
  bool noSpill = false;      // its registers do not spill: no more values than regs at any place
  bool splatLocal = false;   // VSplat may stand in a vector loop (vl and predicates unchanged)
  bool redMax = false;       // scalable: VRed of FMin and FMax
  bool splatAdd = false;     // a product plus a splat stays two operations: the sum takes the scalar
  bool realign = false;      // misaligned loads from aligned ones (VLoad aux 3, VAlignCtl, VRealign)
  bool ralSad = false;       // realigned only operands of fused VAccW (sad), all loads, no peel; lo the vector at a
  u8 fround[2] = {};         // the FRoundMode bits of FRound in f32 and f64 lanes
  bool unpack = false;       // realigned whole vectors of narrower elements, unpacked (VUnpack)
  bool widen = false;        // VUnpack of halves, unsigned, for values computed in narrower elements
  bool packSat = false;      // VNarrow aux 1 and 2, VStore noOvf and sign saturate (signed, unsigned)
  u8 xfer = 0;               // instructions' worth of a word from vector lanes (VAll, VFirst, VLoaded)
  u8 widenCost = 1;          // extra vector cost per halving of a widening load / narrowing store
  u8 cmpCost = 2;            // vector cost of a lane compare
  u8 cvtBits = 0;            // VC_CVT: IToF rounds correctly only integers of these signed bits (0 all)
  u8 perm = 0;               // byte permutes within blocks of perm bytes (VPerm, VLoad and VStore aux 4)
  bool reverse = false;      // VReverse of full fixed-width vectors
  bool avg = false;          // UAvg on 8- and 16-bit lanes
  bool shiftBy = false;      // shifts also by the splat of a count below the lane width
  u8 shiftVar[2] = {};       // shifts by the counts of lanes of these bytes (1 | 2 | 4 | 8): Shl and ShrL, ShrA
  u8 abd = 0;                // UAbd on lanes of these bytes (1 | 2 | 4)
  u8 accw = 0;               // VAccW: byte lanes summed into lanes of these bytes (0 none)
  bool sad = false;          // VAccW of the absolute differences of two byte vectors
  bool dotw = false;         // VAccW of the products of two vectors of signed halfwords into words
  u8 mulhi = 0;              // MulHU on lanes of these bytes (2 | 4)
  u8 mulhs = 0;              // MulHS on them
  bool mulLong = false;      // products of 2-byte lanes in words, shifted into halves again, in four operations
  enum MulRound : u8 { NO_ROUND,
                       WRAPS,
                       SATURATES } mulhrs = NO_ROUND;  // MulHRS, and what it makes of -1 * -1
  enum Dot4 : u8 { NONE = 0,
                   U8S8 = 1,
                   U8U8 = 2 };
  u8 dot4 = NONE;            // four products accumulated in a word (Dot4 bits)
  bool bswap = false;        // Bswap of 16-, 32- and 64-bit lanes
  bool bitops = false;       // Clz, Ctz, Popcnt, BitRev of integer lanes
  u8 clmul = 0;              // Clmul, ClmulH on lanes of these bytes (8)
  u8 zip[2] = {};            // VZip on lanes of these bytes (1 | 2 | 4 | 8): interleaved halves, even and odd lanes
  bool permPart = false;     // VStore aux 4 of fewer bytes than a block
  bool casts = false;        // VMach 0, a cast: registers of bytes in memory order, whatever their lanes
  bool halves = false;       // copies of 8-byte vectors (MMX) through these registers
  bool slp = false;          // 2-wide f64 SLP (VPack, VSwap, 2-lane VLoad/VStore)
  bool permMem = false;      // VPerm reads a constant control from memory (no register)
  bool earlyUnroll = false;  // unroll fixed-width EarlyExit loops 4x
  u8 entry = 0;              // bytes of an EarlyExit loop's single vectors ahead of its aligned loop, 0 = bytes
  u16 own16 = 0;             // VecOwn16
  bool flushes = false;      // float lanes take denormals as zero (no form of exact lanes: lowerVec16)
  bool words = false;        // vectors in integer registers, lowered to word operations (lowerWordVectors)
  u32 width(u8 ty) const { return isVecFloat(ty) && fpBytes ? (u32)fpBytes : bytes; }
  u32 maxBytes() const { return fpBytes > bytes ? (u32)fpBytes : bytes; }
  // lanes narrower than the word in integer registers: logic, equality masks
  // and search loops of aligned words
  void setWords(u32 wordBytes, u32 nregs) {
    bytes = align = wordBytes;
    regs = nregs;
    words = alignSearch = true;
    cmpCost = 5;
    for (u32 k = 0; 1u << k < wordBytes; k++)
      caps[k] = VC_LOGIC | VC_CMP;
  }
};

// costs of a target's instructions that the generic passes weigh (codegen's
// Target implements them): the instructions that put constant v into a
// register, those for v as the second operand of op (Add, And, Or, Xor; 0
// for an immediate), and those of a word MulHU
struct TargetCost {
  virtual u32 constCost(i64 v) const { return 1; }
  virtual u32 immCost(Op op, i64 v) const { return constCost(v); }
  virtual u32 mulHighCost() const { return 1; }
};

enum AbiExt : u8 { ABI_EXT_TYPE,
                   ABI_EXT_NONE,
                   ABI_EXT_SEXT32 };

// a fence's order: of the thread, or before (PRE) or after (POST) the atomic load or
// store next to it, by "C/C++11 mappings to processors" (Sewell et al., Cambridge)
enum Fence : u8 { FENCE_SEQ_CST,
                  FENCE_ACQUIRE,
                  FENCE_RELEASE,
                  FENCE_ACQ_REL,
                  FENCE_PRE_LOAD,
                  FENCE_POST_LOAD,
                  FENCE_PRE_STORE,
                  FENCE_PRE_STORE_SC,
                  FENCE_POST_STORE,
                  FENCE_KINDS };
// (BPF's codes of its atomic operations)
enum AtomicOp : u8 { AO_ADD = 0x00,
                     AO_LOAD = 0x10,
                     AO_OR = 0x40,
                     AO_AND = 0x50,
                     AO_XOR = 0xa0,
                     AO_XCHG = 0xe0,
                     AO_FENCE = 0xf0 };
// TSO only delays stores past later loads; full barriers after stores and loads
// leave none to do before a load
constexpr u16 FENCES_ALL = (1u << FENCE_KINDS) - 1;
constexpr u16 FENCES_TSO = 1u << FENCE_SEQ_CST | 1u << FENCE_POST_STORE;
constexpr u16 FENCES_FULL = FENCES_ALL & ~(1u << FENCE_PRE_LOAD);

struct AsmBlob {
  static constexpr bool relocatable = true;
  static constexpr bool zeroInit = true;
  Vec<u8> bytes;
  Vec<u32> outRegs, inRegs, clobRegs;
  Vec<u8> outTys;
  bool vol = false, readMem = false, clobMem = false, clobCC = false, push = false;
};

struct IRModule {
  Arena A;
  Vec<IRFunc*> funcs;
  Vec<Global> globals;
  Vec<AsmBlob> asms;
  Vec<Vec<u8>> texts;  // code as given, of functions with IRFunc::text
  u32 mainIdx = 0;
  bool hasMain = false;
  bool wholeProgram = false;                // standalone AOT executable: all callers and vtables are visible
  u8 size = 0;                              // 1: -Os, 2: -Oz
  u8 level = 0;                             // -O level
  bool keepPlaces = false;                  // equal calls stay apart if their Loc::line or site differs: the program looks at them
  bool clearStale = false;                  // no dead value stays in a register or spill slot over a call: a collector searches the stack
  bool verifyIr = false;                    // --verify-ir: check SSA between optimizer groups
  bool branchStats = false;                 // --branch-stats: profiled branches against the static heuristics
  bool contract = true;                     // -ffp-contract=fast: a * b + c into fused multiply-adds (-O2)
  bool assoc = true;                        // -fassociative-math: float sums reassociated (-O2)
  bool minMax = true;                       // float minima and maxima in lanes, a zero result's sign any (but -fno-associative-math)
  bool fast = false;                        // -ffast-math: approximate division and square root (VC_FAPPROX)
  bool wrapv = false;                       // -fwrapv: signed overflow is defined in C
  bool mathErrno = true;                    // C's sqrt sets errno for negative arguments
  bool softDouble = false;                  // Target::softDouble (f64 lowered in software)
  bool strictAlias = false;                 // -fstrict-aliasing: TypeClass disambiguates (-O2)
  bool restricts = false;                   // parameters declared restrict (Inst::tc)
  const std::atomic<bool>* stop = nullptr;  // CompileOptions::stop, looked at between passes
  bool stopped() const { return stop && stop->load(std::memory_order_relaxed); }
  u32 wordBits = 64;  // IT_W width; wider integers are IT_I64 (and IT_I32 when 16)
  // the width of addresses (ObjTarget::ptrBits): narrower than the word, a
  // pointer's value is its extension (zero, sign with ptrSigned), and the
  // address operand of an access counts modulo 2^ptrBits
  u32 ptrBits = 64;
  bool ptrSigned = false;
  // the alignment frames keep, and that slots may claim (larger where the
  // backend realigns frames without alloca): above it alignSlots' rounding
  u32 stackAlign = 16, slotAlign = 16;
  // the alignment that suffices for accesses of n bytes: at most the C ABI's
  // largest (Target::maxAlign), 0: n
  u32 maxAlign = 0;
  u32 accessAlign(u32 n) const { return maxAlign && maxAlign < n ? maxAlign : n; }
  bool bigEndian = false;
  u16 fences = FENCES_FULL;  // by Fence: those that need an instruction, the others only order the code
  u32 orderAsm = ~0u;        // the empty asms entry that stands for them
  u8 abiExt = 0;             // AbiExt of the target
  // constant products of at most this many signed digits become shifts and
  // adds where multiplication is slow (IA-64: through the float unit)
  u8 mulDigits = 0;
  // likewise for constants that fit a signed immediate of mulImm bits
  // (PowerPC mulli, faster than its register form on some CPUs)
  u8 mulImmDigits = 0, mulImm = 0;
  // the CPU model's word latencies: divisions by constants stay where the
  // divide is faster; 0: no model
  u16 latAlu = 0, latShift = 0, latMul = 0, latDiv = 0, latFAdd = 0, latFMA = 0;
  u8 width = 0;  // the CPU model's instructions issued per cycle, 0: no model
  // counts k where y + (x << k) is one instruction: products by 2^a + 2^b
  u64 shAdd = 0;
  // counts k where (x << k) - y is one instruction
  u64 shSub = 0;
  // the target's costs, null: TargetCost's defaults
  const TargetCost* cost = nullptr;
  bool ownHelpers = false;  // the target's runtime helpers (Target::helpers) replace the generic ones
  Vec<u8> reach;            // by function: reachable from the roots before the generic expansion
  // FT_PREFETCH: bytes ahead of an address stream, and the cache line
  u32 prefetchAhead = 0, prefetchLine = 0;
  u8 cloop = 0;                     // CloopLimit bits of the target's count register
  u8 froundModes = 0x1f;            // FT_FROUND: the FRoundMode bits the target has
  u8 fminmaxModes = 1u << FMM_ORD;  // FT_FMINMAX: the FMinMaxMode bits the target has
  bool halfFromDouble = true;       // FT_F16CVT: f64 to f16 in one rounding (else __truncdfhf2)
  bool excess = false;              // Target::excessFloat: a cast to the same float type is an FConv
  bool satAbs = false;              // Target::satAbs: Abs aux 1 without expansion
  bool fpAligned = false;           // Target::fpAligned: misaligned float accesses as integers
  AddrModes addr;                   // the target's address modes
  u8 cc = 0;                        // CallConv of the target
  u8 longDouble = RF_64;            // Target::longDouble
  u64 features = 0;                 // Feature bits of the target
  VecUnit vec;                      // the target's vector unit (FT_VEC)
  bool debug = false;
  Vec<DbgType> dbgTypes;
  Vec<DbgGlobal> dbgGlobals;
  Vec<u8> escapes;                  // by global: its address may be in other hands (escapeAnalysis)
  Vec<CallSig> sigs;                // signatures of indirect calls
  const char* syscallFn = nullptr;  // Target::syscallFn
  const char* argsFn = nullptr;     // Target::argsFn
  bool hunk = false;                // ObjTarget::hunk: argsFn in every program
  bool softFloat = false;           // floats passed and returned as integers
  i32 tlsStart = -1;                // __rv_tls_start(initial stack pointer), called before main (TlsAbi::set)
  i32 tlsBlock = -1;                // JIT_TLS_BLOCK (Target::jit) or __rv_tp (TlsAbi::get, lib/sys/ppc-macos.rv)
  i32 tlsDesc = -1;                 // its argument, a global
  bool tlsPtr = false;              // a variable's Op::Global is then its offset from what that returns
  Vec<i64> tlsAt;                   // and by global a thread-local variable's offset in the block
  i32 tlsDir = -1;                  // PE executables: the TLS directory, a global
  bool tlsEach = false;             // each thread-local variable has a descriptor (tlsAt), tlsBlock's argument for its address
  i32 tlvSig = -1;                  // Mach-O: the signature of the descriptors' functions, called in place of tlsBlock
  u32 trap = 0, trapBytes = 0;      // ObjTarget::trap
  bool pe = false, macho = false;   // Target::pe, macho
  bool libCalls = false;            // Target::libCalls
  bool interpose = false;           // a PIC object: its exported functions may be replaced at load time
  bool dynamic = false;             // ELF, dynamically linked: addresses of imported functions are words the loader fills
  Vec<Sym> imports;                 // libCalls: the functions system calls name, "dll!function"
  Vec<u32> importOf;                // of a name, the index in imports + 1
  i32 ehFrame = -1;                 // the global of the frame table (eh_frame()), -1 none
  i32 ehTable = -1;                 // the global of the C++ exception tables that the program registers
  u32 ehPersonality = 0;            // the function they name
  bool emitEhFrame = false;         // emit standard ELF .eh_frame section in object files (C++ exceptions)
  bool regStack = false;            // IA-64 register stack or SPARC windows: Op::Bsp flushes them
  bool framePtr = false;            // Op::Fp reads the frame pointer (frame_pointer(), else 0)
  u32 raOnStack = 0;                // the return address is these bytes below the stack arguments; 0: Op::RetAddr
  bool balance = false;             // sums as balanced trees (wide in-order issue)
  u8 unroll = 0;                    // runtime unrolling of small loops by up to this factor (--unroll)
  bool unrollKnown = false;         // only those of constant trip counts
  bool jitFast = false;             // fast JIT opt tier: SROA/CSE/inline/hoist/loads, skip heavy AOT passes
  bool tierFast = false;            // Tier-1.5 fast SSA baseline: 1-pass SROA/fold/simplify + fast regalloc
  bool hasPgo = false;              // profile-guided optimization data loaded (-fprofile-use)
  i8 mainCalled = -1;               // -1 unknown, 0 main never called/addressed, 1 called/addressed
  Vec<u32> vecConsts;               // by Sym, the bytes in a name: the global with that vector, index + 1
  bool hostHelpers = false;         // runtime helpers it lacks are this process's
  Vec<u32> funcBySym;               // by Sym: func index + 1 (0 none)
  u32 funcBySymN = 0;
};
u32 helperFunc(IRModule& m, std::string_view name);
// this process's version of a runtime helper, for JIT code compiled without the preludes
struct HostHelper {
  const char* name;
  void* addr;
  u8 ret, nparams, param[3];
};
const HostHelper* hostHelper(std::string_view name);
u32 findGlobal(const IRModule& m, Sym name);

inline bool isCmp(Op o) { return o >= Op::Eq && o <= Op::LeU; }
inline bool isCall(Op o) { return o == Op::Call || o == Op::CallInd; }
inline bool isFloatOp(Op o) {
  return (o >= Op::FAdd && o <= Op::FLe) || (o >= Op::IToF && o <= Op::FConv) || (o >= Op::FSqrt && o <= Op::FMA) || o == Op::FRound || o == Op::FRint;
}
inline bool isFCmp(Op o) { return o >= Op::FEq && o <= Op::FLe; }
inline bool hasFMinMax(const IRModule& m, u8 mode) {
  return (m.features & FT_FMINMAX) != 0 && mode < FMM_COUNT && ((m.fminmaxModes >> mode) & 1) != 0;
}
// true when FMin(a, c, FMM_ORD) / FMax(a, c, FMM_ORD) is bit-identical to FMM_NUM
inline bool isSafeFMinMaxNumConst(Op op, const Inst* c) {
  if (!c || c->op != Op::Const || (c->ty != IT_F16 && c->ty != IT_F32 && c->ty != IT_F64))
    return false;
  u32 n = floatBits(c->ty), m = n == 64 ? 52 : n == 32 ? 23
                                                       : 10;
  u64 bits = (u64)c->imm & lowMask(n), frac = lowMask(m), exp = lowMask(n - 1) & ~frac;
  if ((bits & exp) == exp && (bits & frac))
    return false;
  u64 sign = 1ull << (n - 1);
  return op == Op::FMin ? bits != 0 : bits != sign;
}
// writes to memory besides Store and VStore (the atomics also read)
inline bool isMemWrite(Op o) { return o == Op::MemCopy || o == Op::MemSet || o == Op::AtomicRmw || o == Op::AtomicCmpXchg || o == Op::StoreTrap; }
// effects on memory: calls, system calls, inline assembly and the writes above
inline bool isMemEffect(Op o) { return isCall(o) || o == Op::Syscall || o == Op::Asm || o == Op::VMachMem || isMemWrite(o); }
// the low bits of such an operand, false if it is no constant (-O0 folds none)
bool machConst(const Inst* i, i64& v);
inline u32 machConsts(const Inst* i) { return i->op == Op::VMach || i->op == Op::VMachMem ? (u32)((u64)i->imm >> 62) : 0; }
inline i64 fenceImm(Fence k) { return AO_FENCE | (i64)k << 8; }
inline bool isFence(const Inst* i) { return i->op == Op::AtomicRmw && (i->imm & 0xff) == AO_FENCE; }
inline Fence fenceKind(const Inst* i) { return (Fence)(i->imm >> 8); }
inline bool isVaArea(Op o) { return o == Op::VaStack || o == Op::VaSaved; }
inline bool isStackOp(Op o) { return o == Op::Alloca || o == Op::StackSave || o == Op::StackRestore; }
inline bool isMemBarrier(Op o) { return isMemEffect(o) || isStackOp(o); }
inline bool wantMemOp(const IRModule& m, Op o, i64 constLen) {
  (void)o;
  if (!(m.features & FT_REP_MEM))
    return false;
  if (m.size)
    return true;
  if (m.level >= 2 && (m.features & (FT_ERMS | FT_FSRM)))
    return constLen >= 2048;
  return false;
}
static_assert((u32)Op::COUNT <= 192, "Op::COUNT exceeds 192-bit mask");
inline bool isPure(Op o) {
  constexpr auto m = [](u32 hi) constexpr -> u64 {
    auto b = [&](Op x) -> u64 {
      u32 v = (u32)x;
      return (v >> 6) == hi ? (1ull << (v & 63)) : 0ull;
    };
    return b(Op::Store) | b(Op::Call) | b(Op::CallInd) | b(Op::Syscall) |
           b(Op::Br) | b(Op::CondBr) | b(Op::Ret) | b(Op::DbgValue) |
           b(Op::Switch) | b(Op::JumpTable) | b(Op::CountSet) | b(Op::CountBr) |
           b(Op::VLen) | b(Op::VStore) | b(Op::VLoaded) | b(Op::Prefetch) |
           b(Op::BuildError) | b(Op::SlotEnd) | b(Op::Bsp) | b(Op::Fp) | b(Op::RetAddr) | b(Op::Pc) | b(Op::MemCopy) |
           b(Op::MemSet) | b(Op::Asm) | b(Op::VMachMem) | b(Op::AtomicRmw) | b(Op::AtomicCmpXchg) |
           b(Op::Alloca) | b(Op::StackSave) | b(Op::StackRestore) | b(Op::EhPtr) | b(Op::EhSel) |
           b(Op::Safepoint) | b(Op::PatchJmp) | b(Op::LoadTrap) | b(Op::StoreTrap);
  };
  static constexpr u64 IMPURE[3] = {m(0), m(1), m(2)};
  u32 v = (u32)o;
  return !(IMPURE[v >> 6] & (1ull << (v & 63)));
}
inline bool isPure(Inst* i) { return isPure(i->op) && !i->vol && !((i->op == Op::Clz || i->op == Op::Ctz) && i->sign); }
// a call of one result word: legalization returns a wide integer's high
// word by a CallRes, which must stay right after its call
inline bool oneWordRet(const IRFunc* g) { return g->abi.retTy.n <= 1 && !(g->abi.retTy.n && isWideTy(g->abi.retTy[0])); }
inline bool isConstCall(const IRModule& M, const Inst* i) {
  return i->op == Op::Call && (u32)i->imm < M.funcs.n && M.funcs[(u32)i->imm]->isConst && oneWordRet(M.funcs[(u32)i->imm]);
}
inline bool isPureCall(const IRModule& M, const Inst* i) {
  return i->op == Op::Call && (u32)i->imm < M.funcs.n && (M.funcs[(u32)i->imm]->isPure || M.funcs[(u32)i->imm]->isConst) &&
         oneWordRet(M.funcs[(u32)i->imm]);
}
const char* opName(Op o);
void addArg(Inst* i, Inst* a);
void removeUser(Inst* v, Inst* user);
void irResetUserPlaces();  // of removeUser(), before another module
void removeDeadUsers(Inst* v);
void removeFormerUsers(Inst* v);  // those that take other values since
void replaceAllUses(Inst* old, Inst* nw);
void irRewriteUsers(Inst* from, Inst* to, const Vec<Inst*>& users);
inline void irAddEdge(Block* from, Block* to) {
  from->succs.push(to);
  to->preds.push(from);
}
Inst* irEmitBr(IRFunc* f, Block* from, Block* to, const Loc& loc);
Inst* irEmitPatchJmp(IRFunc* f, Block* from, Block* fallback, u32 tag, const Loc& loc = IRFunc::zeroLoc);
Inst* irEmitCondBr(IRFunc* f, Block* from, Inst* cond, Block* t, Block* e, const Loc& loc);
Block* irBlockAfter(IRFunc* f, Block* after, const Block* like = nullptr);
Inst* irCloneInst(IRFunc* f, Inst* i, Block* b, const Vec<Block*>* bm = nullptr, bool push = false);
// the blocks of body copied to cb with the edges among them and those that leave (whose phis take
// the copies' values), map: the copies by id. Phis of H with an entry in map are not copied, nor
// stop and its edges; the edges into H's copy are the caller's
void irCopyRegion(IRFunc* f, const Vec<Block*>& body, const Vec<Block*>& cb, IdVec<Inst*>& map, Block* H, Inst* stop = nullptr);
void releaseBody(IRFunc* f);
// detaches u from its operands
void dropArgs(Inst* u);
// paths no longer pass X on their way through S: what X's markers set is unknown
// from S's start (end: its end) on
void passMarkers(IRFunc* f, Block* X, Block* S, bool end = false);
// x keeps only its low bits: markers that show more of it, or of values of which users
// read only low bits computed from it, lose their value (seen: by id, of this function)
void dropMarkers(IRFunc* f, Inst* x, u32 bits, Vec<u8>& seen);
// a block of its own, after `after` in f's blocks (null: last), for the edges into b
// from its predecessors ks (ascending), in the place of the first: b's phis take their
// values from it, merged by phis there where they differ
Block* splitEdges(IRModule& M, IRFunc* f, Block* b, const Vec<u32>& ks, Block* after, const Loc& loc);
// counts changes of operands and uses (the helpers below), for irCleanup
extern thread_local u64 irEpoch;
// counts changes to memory ops, calls, or address expressions, for Opt::loads()
extern thread_local u64 memEpoch;
inline bool isMemOrAddrOp(Op o) {
  static_assert((u32)Op::COUNT <= 192, "Op::COUNT exceeds 192-bit mask");
  constexpr auto m = [](u32 hi) constexpr -> u64 {
    auto b = [&](Op x) -> u64 {
      u32 v = (u32)x;
      return (v >> 6) == hi ? (1ull << (v & 63)) : 0ull;
    };
    return b(Op::Load) | b(Op::Store) | b(Op::VLoad) | b(Op::VStore) |
           b(Op::LoadTrap) | b(Op::StoreTrap) |
           b(Op::Call) | b(Op::CallInd) | b(Op::Syscall) | b(Op::MemCopy) |
           b(Op::MemSet) | b(Op::Asm) | b(Op::VMachMem) | b(Op::AtomicRmw) | b(Op::AtomicCmpXchg) |
           b(Op::VaStack) | b(Op::VaSaved) | b(Op::Alloca) | b(Op::StackSave) |
           b(Op::StackRestore) | b(Op::Ret) | b(Op::Slot) | b(Op::Global) |
           b(Op::Add) | b(Op::Sub) | b(Op::Phi) | b(Op::Select);
  };
  static constexpr u64 MASK[3] = {m(0), m(1), m(2)};
  u32 k = (u32)o;
  return (MASK[k >> 6] & (1ull << (k & 63))) != 0;
}
u32 markReachable(IRFunc* f);
void irCleanup(IRFunc* f, bool cyclicDce = true);
bool pruneDeadEh(IRFunc* f, const Vec<u8>* noThrow = nullptr);
// unreachable blocks lose their edges out (also cycles of them), so walks
// over predecessors see only reachable blocks
void cutUnreachable(IRFunc* f);
// the same after b, a block of f without edges in, was the only one that lost any; in is reached
void cutFrom(IRFunc* f, Block* b, const Block* in);
// whether the address of x (a Slot, Global or Arg) may reach other code: all
// values derived from it by adding integers must be addresses of loads and
// stores into it, or compared; with uses, the escaping uses are collected instead
// With m, also follow a private parameter through direct calls.
bool addressEscapes(Inst* x, Vec<Inst*>* uses = nullptr, const IRModule* m = nullptr);
// IRModule::escapes for every global: exported ones of an object (other
// code can take their address) and those whose address escapes anywhere
void escapeAnalysis(IRModule& m, bool program);
// memory disambiguation (the optimizer, memory operands of instruction
// selection): the stack slot or global an address points into (null if
// unknown); the address without its constant terms, which go to off
Inst* addrObject(Inst* a);
// whether one address derives from a restrict parameter and the other from
// another parameter or object: their accesses do not overlap (C11 6.7.3.1)
bool restrictApart(const IRModule& m, Inst* a, Inst* b);
Inst* addrBase(Inst* a, i64& off);
bool addrRange(Inst* a, u32 sz, Inst*& base, i64& lo, i64& hi);
bool readOnlyObject(const IRModule& m, Inst* obj);
// whether accesses of type classes a and b may overlap: always without
// strict aliasing, else when one is TC_ANY or both are the same
inline bool classesAlias(const IRModule& M, u8 a, u8 b) {
  if (a == TC_RO || b == TC_RO)
    return false;
  return !M.strictAlias || !a || !b || a == b;
}
// whether a store of n bytes at s (0: unknown) may write the bytes a load
// of m bytes at l reads; priv(obj): no address of unknown origin reaches obj;
// accesses of classes cs and cl overlap where their addresses do not tell
bool mayAliasImpl(const IRModule& M, Inst* s, u32 n, Inst* l, u32 m, bool (*priv)(Inst*, void*), void* ctx, u8 cs, u8 cl);
template <class P>
bool mayAlias(const IRModule& M, Inst* s, u32 n, Inst* l, u32 m, P priv, u8 cs = TC_ANY, u8 cl = TC_ANY) {
  return mayAliasImpl(M, s, n, l, m, [](Inst* o, void* c) { return (*static_cast<P*>(c))(o); }, &priv, cs, cl);
}
// block ids become positions; ensures f->rpo, f->domOrder, f->domIdom are fresh
void ensureDominators(IRFunc* f);
// block ids become positions; rpo in reverse postorder, order[id] its
// position there (-1 unreachable), idom[id] the immediate dominator
void dominatorTree(IRFunc* f, Vec<Block*>& rpo, Vec<i32>& order, Vec<i32>& idom);
// whether block a dominates block b (after dominatorTree / ensureDominators)
inline bool irDominates(const IRFunc* f, Block* a, Block* b) {
  if (a == b)
    return true;
  u32 aid = a->id, bid = b->id;
  if (aid >= f->domIn.n || bid >= f->domIn.n)
    return false;
  u32 ia = f->domIn[aid], ib = f->domIn[bid];
  return ia && ia <= ib && ib < f->domOut[aid];
}
inline bool irLoopHeader(const IRFunc* f, Block* b) {
  if (b->id >= f->domIn.n || !f->domIn[b->id])
    return false;
  for (Block* p : b->preds)
    if (irDominates(f, b, p))
      return true;
  return false;
}
// Loop headers in a function whose loops change one after the other. The dominators of before answer for a header of two
// edges: one back from a block they were computed for stays so, as no change of a loop makes a way into another, and
// the other enters. Else they are computed anew.
struct LoopHeaders {
  IRFunc* f;
  bool verify;
  Vec<Block*> at;      // the blocks by their ids then
  IdVec<Block*> made;  // by id, of a block made since: the one of then with its dominators
  u64 epoch = 0;
  LoopHeaders(IRFunc* f, bool verify) : f(f), verify(verify) {}
  void compute();
  bool holds() const { return at.n && f->domEpoch == epoch; }
  bool is(Block* h, bool fresh = false);  // fresh: a block made since may enter the loop
  bool known(const Block* b) const { return b->id < at.n && at[b->id] == b; }
  Block* then(Block* b);
  // where the changes add no way between the blocks of then: whether a, one of them, dominates b
  bool dominates(Block* a, Block* b) { return irDominates(f, a, then(b)); }
  void check();
};
// natural loop of back edge latch -> header: marks members in `in`, and if
// body is given fills it in rpo order (if rpo is provided) or reverse walk order
void irLoopBody(IRFunc* f, Block* header, Block* latch, Vec<u8>& in, Vec<Block*>* body = nullptr, const Vec<Block*>* rpo = nullptr);
void irLoopBody(IRFunc* f, Block* header, const Vec<Block*>& latches, Vec<u8>& in, Vec<Block*>* body = nullptr, const Vec<Block*>* rpo = nullptr);
// common structure of a counted loop's header, preheader, latch, exit and counter
struct CountedLoop {
  Block *H = nullptr, *P = nullptr, *L = nullptr, *X = nullptr;
  u32 pk = 0, lk = 0;
  Inst *iv = nullptr, *bound = nullptr, *cmp = nullptr;
  Op lt = Op::LtS;
};
// splits H's predecessors into latches (dominated by H) and a single preheader P
bool irMatchLoopHeader(const IRFunc* f, Block* H, Block*& P, u32& pk, Vec<Block*>& latches);
// matches a single-latch loop header (and single preheader when required)
bool irMatchSingleLatch(const IRFunc* f, Block* H, CountedLoop& cl, bool singlePreheader = true);
// the index of b's only edge from p, ~0u without one or with several
inline u32 irEdgeFrom(const Block* b, const Block* p) {
  u32 at = ~0u, n = 0;
  for (u32 k = 0; k < b->preds.n; k++)
    if (b->preds[k] == p) {
      at = k;
      n++;
    }
  return n == 1 ? at : ~0u;
}
// marks i dead and detaches it from its operands' user lists
void killInst(Inst* i);

// a pass that rebuilds each block's instructions, replacing some (expand,
// legalize, softfp, half): new ones go to out in block cur at loc, the
// replaced ones to dead
struct Rewriter {
  IRModule& M;
  IRFunc* f;
  Block* cur = nullptr;
  Loc loc;
  Vec<Inst*> out, dead;
  Rewriter(IRModule& m, IRFunc* fn) : M(m), f(fn) {}
  Inst* mk(Op op, u8 ty, Inst* a = nullptr, Inst* b = nullptr);
  Inst* konst(u8 ty, i64 v);  // a constant of ty, canonical
  Inst* call(const char* name, u8 ty, Inst* a, Inst* b = nullptr, Inst* c = nullptr);
  // out becomes cur's instructions
  void place();
  // removes the dead: all marked first, then each operand's dead users at
  // once (a value of thousands of users loses many)
  void sweep();
};
// the reachable blocks in reverse postorder, block ids unchanged
const Vec<Block*>& irRPO(IRFunc* f);
void reversePostorder(IRFunc* f, Vec<Block*>& rpo);
// the integer registers a loop (its blocks marked in by id) takes
// live: the count of liveValues at its header, -1 to leave out what lives through the loop
i32 loopValues(IRFunc* f, const Vec<Block*>& blocks, const Vec<u8>& in, i32 live, bool indexed = false);
// by block: the integer values of other blocks that take a register and are used from its start on, in the same round of
// the loops around it
void liveValues(IRFunc* f, Vec<i32>& count);
// removes one CFG edge and the matching phi operands
void removeEdge(IRFunc* f, Block* from, Block* to);
void removeOutEdges(IRFunc* f, Block* from);
// moves the edge p -> oldSucc to p -> newSucc at the same successor position (a
// Switch keeps its order); oldSucc loses the edge's phi operands, newSucc's phis
// are the caller's
void moveEdge(IRFunc* f, Block* p, Block* oldSucc, Block* newSucc);
// the target of terminator t when its condition (Switch: value) is v
Block* decided(Inst* t, i64 v);
// Switch terminators become compare trees and jump tables (comp/switch.cc)
void lowerSwitches(IRModule& m, IRFunc* f);
// before any other transformation
void signedSteps(IRModule& m, IRFunc* f);
void optimize(IRModule& m, IRFunc* f, u32 level);
void optimizeFast(IRModule& m, IRFunc* f);
bool disablePass(std::string_view name);  // false: no pass of that name
void printPassStats(FILE* out);
// inlines calls bottom-up over the call graph (-O1); program: no exported
// functions besides main, a function called once is inlined at any size
void inlineCalls(IRModule& m, bool program, bool release = true);
// only the functions that have to be (the attribute always_inline)
void inlineAlways(IRModule& m);
// in-out pointer parameters of private functions as values and results
void promoteArgs(IRModule& m, u32 firstNew);
// the functions only marks (all without it)
void irPrint(IRModule& m, FILE* out, const Vec<u8>* only = nullptr);
// verifies SSA invariants on f (fatals on violation)
void irVerify(const IRModule& m, IRFunc* f, const char* stage);
// values live past a landing pad go through stack slots
void demoteOverPads(const IRModule& m, IRFunc* f);
void legalize(IRModule& m, IRFunc* f);
// misaligned loads and stores of floats as those of integers
void misalignedFloats(IRModule& m, IRFunc* f);
bool slpVectorize(IRModule& m, IRFunc* f);
// small counted loops of unknown trip counts unrolled with a remainder loop (comp/unroll.cc)
bool unrollRuntime(IRModule& m, IRFunc* f);
// Copies of code for speed pay where they save an executed operation per run of their
// function for every COPY_GAIN operations added (by the estimated frequencies, which
// are sound by margins only)
constexpr u32 COPY_GAIN = 4;
inline bool copyPays(double saved, double ops) { return saved * COPY_GAIN >= ops; }
// a loop unrolled by hand at header loop (comp/reroll.cc): its rolled copy at
// head, entered from guard where it runs the same steps; unreroll removes it
struct Rerolled {
  Block *head, *guard, *loop;
  u32 copies;
};
bool reroll(IRModule& m, IRFunc* f, Block* h, Rerolled& out);
void unreroll(IRFunc* f, Rerolled& r);
// the loop at header H over a counter, its stepped variables in closed form
// (comp/linear.cc), and what unlinearize restores
struct Linear {
  struct Var {
    Inst *phi = nullptr, *init = nullptr, *next = nullptr;
    i64 d = 0;
    Inst* ext = nullptr;                 // the extension each step goes through
    Inst* via = nullptr;                 // the phi's extension that the loop uses in its place
    Inst *val = nullptr, *last[2] = {};  // in the loop, and after it (of phi and via)
  };
  struct Taken {  // an instruction out of its block
    Inst* inst;
    Block* b;
    u32 at;
    Inst* args[2];
  };
  struct Out {  // operand k of w, after the loop: x of the last iteration, q takes it
    Inst *w, *x, *q;
    u32 k;
  };
  Block *H = nullptr, *X = nullptr, *Z = nullptr;
  Block *E = nullptr, *L = nullptr;     // a loop tested at its end L: its body, out of H
  Inst *cmp = nullptr, *end = nullptr;  // the test, L's branch
  bool own = false;                     // a new counter
  Vec<Out> outs;
  Vec<Var> vars;
  Vec<Taken> taken;
  Vec<Inst*> made;
  Vec<Pair<Inst*, Inst*>> marks;  // debug markers without their value
};
bool linearize(IRModule& m, IRFunc* f, Block* h, Linear& out);
void unlinearize(IRFunc* f, Linear& r);
// replaces operations the target lacks with generic sequences or helper calls
void expand(IRModule& m, IRFunc* f);
// a multiplier of N + 1 bits: top is bit N
struct Wide {
  bool top;
  u64 lo;
};
u32 ceilLog2(u64 d);
// the multiplier m and the shift sh of a division by d (Granlund and
// Montgomery, PLDI 1994, figure 6.2) for N-bit words, 1 < d < 2^N, d <= 2^prec:
// n / d = m * n >> (N + sh) for every n < 2^prec; every multiplier above low
// up to m does (theorem 4.2)
Wide chooseMultiplier(u64 d, u32 N, u32 prec, u32& sh, Wide* low = nullptr);
u32 maskSelectOps(const Inst* c, const Inst* t, const Inst* e, u32& mask);
void alignSlots(IRModule& m, IRFunc* f);
// binary16 operations the target lacks: in f32, rounded back (comp/half.cc)
void expandHalf(IRModule& m, IRFunc* f);
// IEEE 754 soft-float lowering for targets without an FPU (comp/softfp.cc)
void lowerSoftFloat(IRModule& m, IRFunc* f, bool doubles);
void softFloatSigs(IRModule& m, bool doubles);
void legalizeQuad(IRModule& m, IRFunc* f);
// whether the generic expansion may turn i into a call of a runtime helper
bool expandCalls(const IRModule& m, const Inst* i);
// the lane operations op on vectors of ty takes: 1 the unit's own, more
// expanded (expand), 0 impossible
u32 vecOp(const IRModule& m, Op op, u8 ty);
// the helper of a float operation without instructions
const char* floatHelper(const Inst* i);
void tidyExpanded(IRModule& m, IRFunc* f, u32 level);
void splitCriticalEdges(IRModule& m, IRFunc* f);
// constants of masks and sums replaced by cheaper ones with the bits that
// matter (-O1: the users' demanded bits, a mask's operand's known zeros)
void shrinkConstants(IRModule& m, IRFunc* f);
// byte swaps left without the swapped load or stores they stayed for (FT_BSWAP_MEM)
// expanded, after the passes that follow the expansion
void expandProducts(IRModule& m, IRFunc* f);
void expandLoneSwaps(IRModule& m, IRFunc* f);
// vectors of a unit in integer words (VecUnit::words) as word operations
void lowerWordVectors(IRModule& m, IRFunc* f);
// 16-byte vectors without a unit that selects them as byte permutes and words (jitCompileFunc)
void lowerVec16(IRModule& m, IRFunc* f);
// a read-only global with these bytes, an equal one of that name prefix if there is one
u32 rodataGlobal(IRModule& M, Vec<u8>&& data, u32 align, std::string_view pfx);
// zeroAbove of f's instructions computed again
void knownZeros(IRModule& m, IRFunc* f);
// add with carry and subtract with borrow from the carries of wide sums (FT_CARRY)
void formCarries(IRModule& m, IRFunc* f);
// the compares of word pairs as borrow chains (LtC, FT_CARRY)
void formWideCompares(IRModule& m, IRFunc* f);
// slots of disjoint lifetimes share memory, SlotEnd markers go (end of -O1);
// emptied marks the blocks that lost some (by id), true if any
bool colorSlots(IRFunc* f, Vec<u8>& emptied);
// a Bswap the target performs within a load or within its stores
bool swapLoad(Inst* bswap);
bool swapStores(Inst* bswap);

struct Module;
void lowerModule(Module& m, IRModule& M);
