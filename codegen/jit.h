// rivr - in-process execution of compiled code
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/link.h"

struct CompileOptions;
struct IRModule;
struct Target;

// the target name of this host, nullptr when rivr cannot run code here
const char* hostTarget();

// Probes the host CPU (via CPUID/xgetbv on x86-64) and enables supported
// extensions on T (e.g. sse4.1, avx, fma; plus avx2 when allowWide is true).
void enableHostExts(Target& T, bool allowWide = false);

// host-provided symbol binding for in-process JIT (checked before dlsym)
struct JitSym {
  const char* name;
  void* addr;
};

// code and read-only data mapped into this process, linked at their
// addresses; with debug info also registered with the GDB JIT interface
struct JitImage {
  u8* base = nullptr;
  u64 size = 0;
  u8* dataBase = nullptr;
  u64 dataSize = 0;
  Layout L;
  Vec<u8> symfile;                 // as an ELF file: for gdb, the symbols of the frame table
  void* entry = nullptr;           // gdb's jit_code_entry
  void* funcTable = nullptr;       // Windows: the registered function table
  Vec<void*> dlHandles;            // dlopen handles for external shared libraries
  struct TlsState* tls = nullptr;  // the threads' blocks of thread-local variables

  JitImage() = default;
  JitImage(const JitImage&) = delete;
  JitImage& operator=(const JitImage&) = delete;
  ~JitImage();
  void load(Obj& o, ObjTarget& T, bool debug, const Vec<const char*>* needed = nullptr,
            const Vec<JitSym>* hostSyms = nullptr);
  void* func(const Obj& o, u32 idx) const { return (void*)(uintptr_t)funcAddr(o, L, idx); }
  void* lookup(const Obj& o, const char* name) const;
};

// Thread-safe, non-fatal in-process IR -> JitImage compilation.
// Returns true on success; on failure writes diagnostics to err (if non-null) and returns false.
bool jitCompileIR(IRModule& M, Target& T, const CompileOptions& opt, JitImage& img, Obj& o, StrBuf* err = nullptr,
                  const Vec<JitSym>* hostSyms = nullptr, const Vec<const char*>* needed = nullptr);

// calls rivr main, function idx of o, with args its (isize argc, **u8
// argv), the result widened per its type
#ifdef __AMIGA__
// lib/selfhost/m68k.rv
extern "C" int __rv_start(uintptr_t entry, const char* line, size_t n);
extern "C" void sys_icache_invalidate(void* p, unsigned long n);
#endif
i64 jitCallMain(const JitImage& img, const Obj& o, u32 idx, u8 retTy, bool is64, bool args, intptr_t argc, char** argv);
