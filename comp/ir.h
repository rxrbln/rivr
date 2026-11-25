// rivr - RISC-like SSA intermediate representation
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "util.h"

// All integer values are machine words (64 bit). Narrow types exist only in
// memory accesses and through explicit SExt/ZExt normalization.
enum class Op : u8 {
  Const, Arg, Slot, Global,
  Add, Sub, Mul, DivS, DivU, RemS, RemU, And, Or, Xor, Shl, ShrL, ShrA,
  RotL, RotR,        // imm = width in bits, the result is zero extended from it
  Neg, Not,
  Bswap,             // reverses the low imm / 8 bytes, zero extended
  Eq, Ne, LtS, LeS, LtU, LeU,
  SExt, ZExt,        // imm = source bit width
  Load, Store,       // size in bytes, sign for loads
  Phi, Call, Syscall,
  Br, CondBr, Ret,
  // floating point, width from the value type (ty, or the operand ty)
  FAdd, FSub, FMul, FDiv, FNeg,
  FEq, FNe, FLt, FLe,  // ordered compares, FNe is true for unordered
  IToF, FToI,          // sign: signed integer side, FToI truncates
  FConv,               // float to float of another width
  // 32-bit targets
  Ext64, Trunc64,      // word to IT_I64 (sign) and back
  MulHU,               // high word of the unsigned word product
  CallHi,              // second result word of the preceding call
  // debug info: the variable imm now has the value of args (lo, hi on 32-bit),
  // no args means unavailable; not a use for dead code elimination
  DbgValue,
};

// IT_W is the integer/pointer word of the target, IT_I64 a 64-bit integer on
// 32-bit targets that legalization splits into word pairs; floats keep their width
enum IType : u8 { IT_VOID, IT_W, IT_I64, IT_F16, IT_F32, IT_F64, IT_F128 };
inline bool isFloatTy(u8 t) { return t >= IT_F16; }
inline u32 floatBits(u8 t) { return t == IT_F16 ? 16 : t == IT_F32 ? 32 : t == IT_F64 ? 64 : 128; }

struct Block;

struct Inst {
  Op op;
  u8 ty = IT_W;
  u8 size = 0;
  bool sign = false;
  bool dead = false;
  u32 id = 0;
  i64 imm = 0;
  u32 aux = 0;           // after legalization: Arg part (1 lo, 2 hi), Call 1 = word pair result
  Vec<u8> argTy;         // after legalization: Call argument types before the split
  u8 lowBits = 0;        // -O1: users read only this many low bits, 0 if unknown
  Loc loc;               // source statement, for debug line tables
  Vec<Inst*> args;
  Vec<Inst*> users;
  Block* bb = nullptr;
  Block* tgt[2] = {nullptr, nullptr};
  Inst* fwd = nullptr;   // replacement of a removed phi
};

struct Block {
  u32 id = 0;
  Vec<Inst*> insts;
  Vec<Block*> preds, succs;
  // SSA construction state
  bool sealed = false;
  bool reachable = false;
  Vec<Inst*> defs;
  Vec<std::pair<u32, Inst*>> incomplete;
  Inst* term() {
    if (!insts.n) return nullptr;
    Op o = insts.back()->op;
    return o == Op::Br || o == Op::CondBr || o == Op::Ret ? insts.back() : nullptr;
  }
};

// debug descriptions from the frontend, only with -g
struct DbgType {
  enum Kind : u8 { Base, Pointer, Array } kind = Base;
  u8 encoding = 0;      // DW_ATE_*
  u32 size = 0;
  Sym name = 0;
  u32 elem = 0;         // element type index for pointers and arrays
  u64 count = 0;
};
struct DbgVar {
  Sym name = 0;
  u32 type = 0;         // DbgType index
  Loc loc;
  bool param = false;
  i32 slot = -1;        // stack slot of variables in memory
};

struct Slot { u32 size, align; };

struct IRFunc {
  Sym name = 0;
  Loc loc;
  u32 index = 0;
  u32 nparams = 0;
  bool retVal = false;
  u8 retTy = IT_VOID;
  Vec<u8> paramTy;
  Vec<DbgVar> dbgVars;  // by frontend variable id
  i32 dbgRet = -1;       // DbgType of the result
  Vec<Block*> blocks;
  Vec<Slot> slots;
  u32 nextId = 0;
};

struct Global {
  Sym name = 0;
  Vec<u8> data;
  u32 align = 1;
  bool ro = true;
};

// how the calling convention passes integers narrower than a word: upper
// bits unspecified (x86-64, AArch64), extended by type like rivr keeps them
// (PowerPC), or by type but 32-bit values sign-extended (RV64)
// target features; the generic expansion (comp/expand.cc) replaces what a
// target lacks
enum Feature : u32 {
  FT_MUL = 1,          // word multiplication
  FT_DIV = 2,          // word division and remainder
  FT_ROT32 = 4,        // 32-bit rotates
  FT_ROT64 = 8,        // 64-bit rotates of 64-bit words
  FT_BSWAP = 16,       // byte reversal of 16 and 32 bits and words in registers
  FT_BSWAP_MEM = 32,   // byte-reversed loads and stores (Bswap of a load, stored Bswap)
  FT_MISALIGNED = 64,  // wide loads and stores at any address
  FT_ALL = 127,
};
const char* featureName(u32 bit);

enum AbiExt : u8 { ABI_EXT_TYPE, ABI_EXT_NONE, ABI_EXT_SEXT32 };

struct IRModule {
  Arena A;
  Vec<IRFunc*> funcs;
  Vec<Global> globals;
  u32 mainIdx = 0;
  bool hasMain = false;
  u32 wordBits = 64;      // IT_W width, 64-bit integers are IT_I64 when 32
  bool bigEndian = false;
  u8 abiExt = 0;          // AbiExt of the target
  u32 features = 0;       // Feature bits of the target
  bool debug = false;
  Vec<DbgType> dbgTypes;
};

inline bool isCmp(Op o) { return o >= Op::Eq && o <= Op::LeU; }
inline bool isFCmp(Op o) { return o >= Op::FEq && o <= Op::FLe; }
bool isPure(Op o);
const char* opName(Op o);
void addArg(Inst* i, Inst* a);
void removeUser(Inst* v, Inst* user);
void replaceAllUses(Inst* old, Inst* nw);
void irCleanup(IRFunc* f);
// removes one CFG edge and the matching phi operands
void removeEdge(Block* from, Block* to);
void optimize(IRModule& m, IRFunc* f, u32 level);
void irPrint(IRModule& m, FILE* out);
void legalize(IRModule& m, IRFunc* f);
// replaces operations the target lacks with generic sequences or helper calls
void expand(IRModule& m, IRFunc* f);
// a Bswap the target performs within a load or within its stores
bool swapLoad(Inst* bswap);
bool swapStores(Inst* bswap);

struct Module;
void lowerModule(Module& m, IRModule& M);
