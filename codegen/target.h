// rivr - machine IR, object model and target interface
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "ir.h"

// registers < VREG0 are physical, above are virtual
const u32 VREG0 = 64;
inline bool isVreg(u32 r) { return r >= VREG0; }

enum MFlag : u8 {
  MF_FRAME = 1,  // imm is relative to stack slot 'sym'
  MF_INARG = 2,  // imm is relative to the incoming stack argument area
};

// r[0..nd) are defs, r[nd..nd+nu) uses; implicit operands come from Target::operands
struct MInst {
  u16 op = 0;
  u8 nd = 0, nu = 0;
  u8 flags = 0;
  u32 r[3] = {0, 0, 0};
  i64 imm = 0;
  u32 sym = 0;   // block, function, global or slot index
  u32 aux = 0;   // implicit register argument count
};

struct MBlock {
  Vec<MInst> insts;
  Vec<u32> succs;
};

struct MSlot { u32 size, align; i64 offset; };

struct MFunc {
  Sym name = 0;
  u32 index = 0;
  u32 nparams = 0;
  Vec<MBlock> blocks;
  u32 nvregs = VREG0;
  Vec<MSlot> slots;
  u32 outArgs = 0;
  bool hasCalls = false;
  u64 usedRegs = 0;
  i64 frameSize = 0;
};

struct RegInfo {
  Vec<u32> order;           // allocation preference
  u64 allocatable = 0;
  u64 callerSaved = 0;
  u64 calleeSaved = 0;
  u32 scratch[2] = {0, 0};  // reserved for spill code
};

// relocation kinds are target specific, interpreted by Target::applyReloc
enum SymKind : u8 { SYM_NONE, SYM_BLOCK, SYM_FUNC, SYM_DATA };
enum RelocSym : u8 { RS_FUNC, RS_DATA };

struct Reloc {
  u32 off;
  u16 kind;
  u8 skind;
  u32 sym;
  i64 addend;
};

struct ObjFunc { Sym name = 0; u32 off = 0, size = 0; };

struct Obj {
  Vec<u8> text;
  Vec<Reloc> relocs;
  Vec<ObjFunc> funcs;
  u32 startOff = 0, startSize = 0;
  Vec<u8> rodata;
  Vec<u32> dataOff;
  Vec<Sym> dataName;
};

struct Target {
  const char* name = "";
  u16 elfMachine = 0;
  u32 elfFlags = 0;
  u64 pageSize = 4096;
  u64 baseAddr = 0x10000;
  RegInfo ri;
  virtual ~Target() {}
  virtual void isel(IRModule& m, IRFunc& f, MFunc& mf) = 0;
  virtual void operands(const MInst& m, Vec<u32>& uses, Vec<u32>& defs, bool& clobber) = 0;
  virtual MInst spillLoad(u32 reg, u32 slot) = 0;
  virtual MInst spillStore(u32 reg, u32 slot) = 0;
  virtual bool isCopy(const MInst& m, u32& d, u32& s) = 0;
  virtual void finalize(MFunc& f) = 0;
  virtual void emit(MFunc& f, Obj& o) = 0;
  virtual void emitStart(Obj& o, u32 mainIdx, bool mainRet) = 0;
  virtual void applyReloc(Obj& o, const Reloc& r, u64 P, u64 S) = 0;
  virtual const char* opName(u16 op) = 0;
  virtual const char* regName(u32 r, char* buf) = 0;
  virtual u8 symKind(u16 op) = 0;
};

Target* targetRV64();
Target* targetARM64();
Target* targetX64();
Target* targetPPC64();
Target* targetByName(const std::string& name);
void regalloc(MFunc& f, Target& T);
bool writeElfExec(const char* path, Obj& o, Target& T);
