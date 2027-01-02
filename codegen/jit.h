// rivr - in-process execution of compiled code
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "codegen/link.h"
#include "comp/compile.h"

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
  bool fixed = false;  // patchCall() is never asked to move its calls
};

// Reusable pre-hashed host symbol table for O(1) resolution across JIT bundle loads
struct JitSymTable {
  Vec<JitSym> syms;
  Vec<Sym> keys;
  Vec<u32> buckets;  // open addressing: index + 1 into syms (0 = empty)
  u32 mask = 0;

  void clear();
  void reserve(u32 n);
  void add(const char* name, void* addr, bool fixed = false);
  void build(const Vec<JitSym>& from);
  const JitSym* find(Sym sym) const;
  const JitSym* find(const char* name) const;
};

// A direct x86-64 call or jump (0xE8/0xE9) to an external symbol
struct JitExtCall {
  static constexpr u32 NO_SLOT = ~0u;
  Sym first;
  u64 second;  // address of the instruction
  u32 slot;    // of extGot and the stubs, for targets that the instruction does not reach
};

// Shared bump-allocated W^X executable code cache for multi-bundle JITs:
// avoids per-bundle mmap/mprotect syscalls via dual-mapped RX/RW aliases on Linux,
// packs hot bundles into shared iTLB pages, reclaims freed bundles via a coalescing
// free list, and keeps cross-bundle calls within direct PC-relative rel32 range
// without ever mapping RWX pages.
struct JitCodeCache {
  struct Chunk {
    u8* base;    // executable (RX) mapping base
    u8* rwBase;  // writable (RW) dual-mapped alias, or nullptr for single-map mprotect fallback
    u64 size;
    u64 used;
  };
  struct FreeBlock {
    u8* base;
    u8* rwBase;
    u64 size;
  };
  struct LiveToken {
    std::atomic<bool> alive{true};
    std::atomic<u32> refs{1};
  };
  Vec<Chunk> chunks;
  Vec<FreeBlock> freeList;
  u64 chunkBytes = 4ull << 20;
  std::atomic_flag lock = ATOMIC_FLAG_INIT;
  std::atomic<u8*> hintBase{nullptr};
  LiveToken* live = nullptr;

  JitCodeCache() = default;
  JitCodeCache(const JitCodeCache&) = delete;
  JitCodeCache& operator=(const JitCodeCache&) = delete;
  ~JitCodeCache();
  u8* reserve(u64 bytes, u8** outRw = nullptr);
  void commit(u64 bytes);
  u8* alloc(u64 bytes, u8** outRw, u64* outSize);
  void release(u8* rx, u8* rw, u64 bytes);
  u8* ensureHintBase(u64 estBytes);
  u8* rwFor(const void* rx) const;
};

// code and read-only data mapped into this process, linked at their
// addresses; with debug info also registered with the GDB JIT interface
struct JitImage {
  u8* base = nullptr;
  u8* rwBase = nullptr;  // writable dual-mapped alias when backed by W^X JitCodeCache
  u64 size = 0;
  u64 lead = 0, slack = 0;  // bytes mapped before base and, with them, beyond size: for data aligned to more than a page
  u8* dataBase = nullptr;
  u64 dataSize = 0;
  bool fromCache = false;
  JitCodeCache* ownerCache = nullptr;
  JitCodeCache::LiveToken* cacheToken = nullptr;
  u64 cacheAllocSize = 0;
  Layout L;
  Vec<u8> symfile;             // as an ELF file: for gdb, the symbols of the frame table
  void* entry = nullptr;       // gdb's jit_code_entry
  void* funcTable = nullptr;   // Windows: the registered function table
  Vec<void*> dlHandles;        // dlopen handles for external shared libraries
  Vec<Pair<Sym, u64>> extGot;  // external symbol name -> GOT slot address (for runtime patching)
  Vec<JitExtCall> extRel32;
  u64 stubVA = 0;  // stub i jumps to the address in extGot[i]
  u32 stubSize = 0;
  struct TlsState* tls = nullptr;  // the threads' blocks of thread-local variables

  JitImage() = default;
  JitImage(const JitImage&) = delete;
  JitImage& operator=(const JitImage&) = delete;
  ~JitImage();
  void load(Obj& o, ObjTarget& T, bool debug, const Vec<const char*>* needed = nullptr,
            const Vec<JitSym>* hostSyms = nullptr, JitCodeCache* cache = nullptr,
            const JitSymTable* symTab = nullptr);
  // Takes `bytes` of a cache for finished code. write(ctx, to, at) fills them in: `to` is where it writes what runs at `at`
  void place(JitCodeCache& cache, u64 bytes, void (*write)(void* ctx, u8* to, u64 at), void* ctx);
  void detachCache();
  void* func(const Obj& o, u32 idx) const { return (void*)(uintptr_t)funcAddr(o, L, idx); }
  void* rwAddr(const void* rx) const {
    if (!rx)
      return nullptr;
    if (rwBase && base) {
      uintptr_t a = (uintptr_t)rx, b = (uintptr_t)base;
      if (a >= b && a < b + size)
        return rwBase + (a - b);
    }
    return const_cast<void*>(rx);
  }
  void* lookup(const Obj& o, const char* name) const;
  const SafepointEntry* lookupSafepoint(const Obj& o, const void* pc) const;
  const TrapSite* lookupTrap(const Obj& o, const void* pc) const;
  bool patchGotSym(Sym sym, void* newAddr);
  bool patchGotSlot(u32 slot, void* newAddr);
  bool patchExtCall(const JitExtCall& call, void* newAddr);
  bool patchCallSym(Sym sym, void* newAddr);
  bool patchGot(const char* name, void* newAddr);
  bool patchCall(const char* name, void* newAddr);
};

// Compatibility scope guard; compiler state is thread-local and strtab is thread-safe,
// so concurrent threads may lower IR and call jitCompileIR() in parallel without locking.
struct JitCompileGuard {
  JitCompileGuard() {}
  ~JitCompileGuard() {}
  JitCompileGuard(const JitCompileGuard&) = delete;
  JitCompileGuard& operator=(const JitCompileGuard&) = delete;
};

// Patch an x86-64 direct rel32 call/jmp instruction (opcode 0xE8/0xE9) in place.
bool jitPatchRel32(void* site, void* target);

// Patch a direct branch instruction in place (x86-64: 5-byte E9/E8 rel32; ARM64: 4-byte b/bl imm26).
// Supports dual-mapped W^X code caches where rwSite != rxSite, with icache flush on ARM64.
bool jitPatchBranch(void* rwSite, const void* rxSite, const void* rxTarget);

// Thread-safe, non-fatal in-process IR -> Obj compilation (before linking/loading into JitImage).
bool jitCompileIRToObj(IRModule& M, Target& T, const CompileOptions& opt, Obj& o, StrBuf* err = nullptr);

// Thread-safe, non-fatal in-process Obj -> JitImage linking/loading (for cached relocatable Objs).
bool jitLoadObj(Obj& o, Target& T, bool debug, JitImage& img, StrBuf* err = nullptr,
                const Vec<JitSym>* hostSyms = nullptr, const Vec<const char*>* needed = nullptr,
                JitCodeCache* cache = nullptr);

// Thread-safe, non-fatal in-process IR -> JitImage compilation.
// Returns true on success; on failure writes diagnostics to err (if non-null) and returns false.
bool jitCompileIR(IRModule& M, Target& T, const CompileOptions& opt, JitImage& img, Obj& o, StrBuf* err = nullptr,
                  const Vec<JitSym>* hostSyms = nullptr, const Vec<const char*>* needed = nullptr,
                  JitCodeCache* cache = nullptr, const JitSymTable* symTab = nullptr);

// calls rivr main, function idx of o, with args its (isize argc, **u8
// argv), the result widened per its type
#ifdef __AMIGA__
// lib/selfhost/m68k.rv
extern "C" int __rv_start(uintptr_t entry, const char* line, size_t n);
extern "C" void sys_icache_invalidate(void* p, unsigned long n);
#endif
i64 jitCallMain(const JitImage& img, const Obj& o, u32 idx, u8 retTy, bool is64, bool args, intptr_t argc, char** argv);
