// rivr - shared compilation pipeline of the static and the JIT mode
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "comp/ir.h"

struct CpuModel;
struct Obj;
struct Target;

struct CompileOptions {
  // -O1 without the transformations that copy code, -O2 with them, -O3
  // larger budgets and prefetching
  u32 optLevel = 0;
  u8 optSize = 0;          // 1: -Os (small code), 2: -Oz (smallest code)
  bool jitFast = false;    // fast JIT compile tier (keep SROA/CSE/inline/loads, skip heavy AOT passes)
  bool tierFast = false;   // Tier-1.5 fast SSA baseline (1-pass SROA/fold/simplify + fast linear-scan regalloc)
  bool baseline = false;   // Tier-1 baseline compile (skip optimize/inline, single-pass fast regalloc)
  bool contract = true;    // -ffp-contract=fast (off: false)
  i8 assoc = -1;           // -f[no-]associative-math; -1: from -O3 on, or -ffast-math
  bool fast = false;       // -ffast-math
  bool mathErrno = true;   // -fno-math-errno: C's sqrt need not set errno
  bool noInline = false;   // -fno-inline
  bool noLoopVec = false;  // -fno-tree-vectorize
  bool noSlp = false;      // -fno-tree-slp-vectorize
  Vec<u8> inputLang;       // per input: 0: -x none/extension, 1: -x c, 2: -x c++
  u32 cStd = 2011;         // -std=STD (1989/1999/2011/2017/2023)
  u32 cxxStd = 1998;       // -std=c++98/03/11 (1998/2011)
  i8 wrapv = 0;            // -fwrapv: C's signed + - * wrap around
  bool cxxLib = false;     // the C++ runtime is linked: libraries may throw
  bool threads = false;    // the C library is linked, which may start threads
  bool safeLocals = true;  // -fno-threadsafe-statics: C++'s local statics without locks
  bool exceptions = true;  // -fno-exceptions: C++ without cleanups for exceptions
  i8 strictAlias = -1;     // -f[no-]strict-aliasing; -1: from -O2 on
  bool debug = false;
  bool startStub = true;  // _start for executables, the JIT calls main itself
  bool object = false;    // relocatable object: all functions, main optional
  bool shared = false;    // shared object: as an object, exported data reached through words of its address
  bool dynamic = false;   // dynamic executable (-pie or -l): undefined externs resolved via PLT/GOT
  bool libc = false;      // linked with -lc: its exit() runs the hooks, after main too so that stdio flushes
  bool dumpIr = false, dumpMir = false, dumpAsm = false;
  bool verifyMir = false;
  const char* emitIr = nullptr;      // --emit-ir: write binary SSA IR after lowering and stop
  bool verifyIr = false;             // --verify-ir: check SSA IR invariants between passes
  bool branchStats = false;          // --branch-stats: with -fprofile-use, each branch and its static evidence
  u64 noFeatures = 0;                // target features to replace by generic code
  bool freeAtExit = false;           // destroy what compile() allocates (leak checkers)
  Vec<const char*> importDirs;       // -I: where imports are looked for after the importer's directory
  Vec<const char*> defines;          // -D/-U: macros of C sources (NAME[=VALUE], or -NAME to undef)
  Vec<const char*> includes;         // -include: headers pre-included before each C source
  const CpuModel* cpu = nullptr;     // --cpu: the list scheduler's model
  const std::atomic<bool>* stop = nullptr;  // set by another thread: the code is not wanted any more
  bool schedStats = false;           // print the model's cycle estimates of each function
  bool optStats = false;             // per-function IR, register allocation and code size, the passes
  i32 unroll = -1;                   // --unroll: runtime unrolling factor, -1: 4
  u32 vecRegs = 0;                   // --vec-regs: the vectorizer's register budget, 0: the unit's
  const char* profileGen = nullptr;  // -fprofile-generate[=FILE]: instrument for PGO
  const char* profileUse = nullptr;  // -fprofile-use[=FILE]: apply PGO profile data
  // -ffunction-sections, -fdata-sections: ELF objects
  bool funcSections = false, dataSections = false;
};

// thread-local variables of a program in the JIT: the words of the module's
// JIT_TLS global (init and state are addresses), which JIT_TLS_BLOCK takes
// and returns the calling thread's variables for
#define JIT_TLS "__rv_tls"
#define JIT_TLS_BLOCK "__rv_tls_block"
struct JitTls {
  const void* init;
  uintptr_t filled, size, align;  // bytes copied from init, of the block (the rest zero)
  void* state;                    // the JIT's
};

// source files to machine code and read-only data in o, which refers to M
void compile(const Vec<const char*>& inputs, Target& T, const CompileOptions& opt, IRModule& M, Obj& o);
// IR module directly to machine code and read-only data in o (no front ends)
void compileIR(IRModule& M, Target& T, const CompileOptions& opt, Obj& o, bool configured = false);
// Fast lock-free single-function JIT pipeline: skips whole-module AOT scaffolding.
// optLevel < 0 selects Tier-1 baseline mode (single-pass linear scan, minimal passes).
bool jitCompileFunc(IRModule& M, IRFunc* f, Target& T, Obj& out, int optLevel = 0);
// the file's bytes, 0-terminated (exits when it cannot be read)
char* readFile(const char* path, u32& len);
