// rivr - in-process execution of compiled code
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Code and data share one mapping, so the PC-relative code model of all
// targets reaches the data. The mapping is never writable and executable
// at once: it is linked while writable, then protected.
#include "codegen/jit.h"
#include "codegen/target.h"
#include "comp/compile.h"
#include "comp/diag.h"
#include "comp/ir.h"
#include <algorithm>
#include <atomic>
#if defined(__x86_64__) || defined(__i386__)
#include <cpuid.h>
#endif
#ifdef _MSC_VER
#include <float.h>
#endif
#include <sys/mman.h>
#include <unistd.h>
#if (defined(__powerpc__) || defined(__arm__)) && defined(__linux__)
#include <sys/auxv.h>
#endif
#if !defined(_WIN32) && !defined(RIVR_NO_DLOPEN)
#include <dlfcn.h>
#endif
#if defined(_WIN32) || (defined(__APPLE__) && !defined(RIVR_NO_DLOPEN))
#define JIT_IMPORTS  // functions of shared libraries by name
#endif
#if defined(__APPLE__) && !defined(__x86_64__)
#include <libkern/OSCacheControl.h>
#endif
#ifndef RIVR_NO_THREADS
#define TLS_BLOCKS  // the thread-local variables of JIT code
#endif
#if !defined(_WIN32) && (!defined(RIVR_NO_THREADS) || (defined(__APPLE__) && defined(__aarch64__)))
#include <pthread.h>
#endif

const char* hostTarget() {
#if defined(RIVR_HOST_TARGET)
  return RIVR_HOST_TARGET;
#elif defined(_WIN64) && (defined(_M_X64) || defined(__x86_64__))
  return "x86-64-windows";
#elif defined(_WIN32) && (defined(_M_IX86) || defined(__i386__))
  return "i386-windows";
#elif defined(__x86_64__) && defined(__APPLE__)
  return "x86-64-macos";
#elif defined(__x86_64__) && defined(__ILP32__)
  return "x32";
#elif defined(__x86_64__)
  return "x86-64";
#elif defined(__aarch64__) && defined(__APPLE__)
  return "arm64-macos";
#elif defined(__aarch64__) && defined(__AARCH64EL__)
  return "arm64";
#elif defined(__riscv) && __riscv_xlen == 64 && defined(__riscv_float_abi_double)
  return "rv64";
#elif defined(__riscv) && __riscv_xlen == 32 && defined(__riscv_float_abi_double)
  return "rv32";
#elif defined(__i386__)
  return "i386";
#elif defined(__powerpc64__) && defined(__LITTLE_ENDIAN__)
  return "ppc64";
#elif defined(__powerpc64__)
  return "ppc64be";
#elif defined(__powerpc__) && !defined(__NO_FPRS__)
  return "ppc";
#elif defined(__ia64__)
  return "ia64";
// the back end uses the hard-float ABI;
// ARMv6 (enableHostExts) only with its optional VFP
#elif defined(__arm__) && defined(__ARM_PCS_VFP) && defined(__ARM_ARCH) && (__ARM_ARCH >= 7 || (__ARM_ARCH == 6 && defined(__ARM_FP))) && !defined(__ARMEB__)
  return "arm";
#elif defined(__alpha__)
  return "alpha";
#elif defined(__mips__) && _MIPS_SIM == _ABI64 && defined(__MIPSEB__)
  return "mips64";
#elif defined(__mips__) && _MIPS_SIM == _ABI64
  return "mips64el";
#elif defined(__mips__) && _MIPS_SIM == _ABIO32 && !defined(__mips_soft_float) && defined(__MIPSEB__)
  return "mips";
#elif defined(__mips__) && _MIPS_SIM == _ABIO32 && !defined(__mips_soft_float)
  return "mipsel";
#elif defined(__hppa__) && defined(__LP64__)
  return "hppa64";
#elif defined(__hppa__) && !defined(__LP64__)
  return "hppa";
#elif defined(__SH4__) && defined(__LITTLE_ENDIAN__)
  return "sh4";
#elif defined(__sparc__) && (defined(__arch64__) || defined(__sparcv9))
  return "sparc64";
#elif defined(__sparc__)
  return "sparc";
#else
  return nullptr;
#endif
}

void enableHostExts(Target& T, bool allowWide) {
#if defined(__x86_64__) || defined(__i386__)
  const uint32_t maxLeaf = __get_cpuid_max(0, nullptr);
  if (!maxLeaf)
    return;  // the 80486 before CPUID
  uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
  __cpuid_count(1, 0, eax, ebx, ecx, edx);
#ifdef __i386__
  allowWide = false;
  if (edx & (1u << 15))
    T.enableExt({"cmov"});
  if (edx & (1u << 25))
    T.enableExt({"sse"});
  if (edx & (1u << 26))
    T.enableExt({"sse2"});
#endif
  if (ecx & (1u << 9))
    T.enableExt({"ssse3"});
  const bool hasSse41 = (ecx & (1u << 19)) != 0;
  const bool hasSse42 = (ecx & (1u << 20)) != 0;
  const bool hasMovbe = (ecx & (1u << 22)) != 0;
  const bool hasPopcnt = (ecx & (1u << 23)) != 0;
  const bool hasOsxsave = (ecx & (1u << 27)) != 0;
  const bool hasAvx = (ecx & (1u << 28)) != 0;
  // X86::enableExt64("avx2"|"avx512") implies PCLMULQDQ, SSSE3, FMA, SSE4.1, SSE4.2, AVX, F16C, and BMI1.
  const uint32_t c1Avx2 =
      (1u << 1) | (1u << 9) | (1u << 12) | (1u << 19) | (1u << 20) | (1u << 27) | (1u << 28) | (1u << 29);
  const bool hasC1Avx2 = (ecx & c1Avx2) == c1Avx2;
  bool osAvx = false, osAvx512 = false;
  if (hasOsxsave && hasAvx) {
    uint32_t xlo = 0, xhi = 0;
    __asm__ volatile("xgetbv" : "=a"(xlo), "=d"(xhi) : "c"(0));
    osAvx = (xlo & 6u) == 6u;
    osAvx512 = (xlo & 0xe6u) == 0xe6u;
  }
  bool hasAvx2 = false, hasAvx512 = false;
  bool hasBmi1 = false, hasBmi2 = false, hasLzcnt = false;
  if (maxLeaf >= 7) {
    __cpuid_count(7, 0, eax, ebx, ecx, edx);
    hasBmi1 = (ebx & (1u << 3)) != 0;
    hasBmi2 = (ebx & (1u << 8)) != 0;
    if (osAvx && allowWide) {
      hasAvx2 = hasC1Avx2 && hasBmi1 && (ebx & (1u << 5)) != 0;
      const uint32_t b7Avx512 =
          (1u << 3) | (1u << 5) | (1u << 8) | (1u << 16) | (1u << 17) | (1u << 28) | (1u << 30) | (1u << 31);
      hasAvx512 = hasC1Avx2 && osAvx512 && (ebx & b7Avx512) == b7Avx512;
    }
  }
  uint32_t maxExtLeaf = 0;
  __cpuid_count(0x80000000u, 0, maxExtLeaf, ebx, ecx, edx);
  if (maxExtLeaf >= 0x80000001u) {
    __cpuid_count(0x80000001u, 0, eax, ebx, ecx, edx);
    hasLzcnt = (ecx & (1u << 5)) != 0;
  }
  // Note: avoid enabling VEX/EVEX (AVX/FMA/AVX-512) for in-process 128-bit JIT unless allowWide is set,
  // because mixing legacy SSE host code with VEX without vzeroupper incurs SSE-AVX transition penalties.
  if (hasAvx512)
    T.enableExt({"avx512"});
  else if (hasAvx2)
    T.enableExt({"avx2"});
  else if (hasSse42)
    T.enableExt({"sse4.2"});
  else if (hasSse41)
    T.enableExt({"sse4.1"});
  // Scalar GPR extensions do not touch YMM/ZMM state, safe regardless of allowWide.
  if (hasBmi1)
    T.enableExt({"bmi"});
  if (hasBmi2)
    T.enableExt({"bmi2"});
  if (hasLzcnt)
    T.enableExt({"lzcnt"});
  if (hasPopcnt)
    T.enableExt({"popcnt"});
  if (hasMovbe)
    T.enableExt({"movbe"});
#elif defined(__powerpc64__) && defined(__linux__)
  (void)allowWide;
  unsigned long hwcap = getauxval(AT_HWCAP);
  unsigned long hwcap2 = getauxval(AT_HWCAP2);
  if (hwcap & 0x10000000ul)  // PPC_FEATURE_HAS_ALTIVEC
    T.enableExt({"altivec"});
  if (hwcap & 0x00001100ul) {  // PPC_FEATURE_ARCH_2_05 (of that level only) or 2_06 and later
    T.enableExt({"fsqrt"});
    T.enableExt({"fprnd"});
  }
  if (hwcap & 0x00000100ul) {  // PPC_FEATURE_ARCH_2_06
    T.enableExt({"isel"});
    T.enableExt({"fpcvt"});
    T.enableExt({"ldbrx"});
    T.enableExt({"popcntd"});
  }
  if (hwcap2 & 0x08000000ul)  // PPC_FEATURE2_ISEL
    T.enableExt({"isel"});
  if ((hwcap & 0x00000080ul) && (hwcap2 & 0x80000000ul))  // PPC_FEATURE_HAS_VSX + PPC_FEATURE2_ARCH_2_07
    T.enableExt({"vsx"});
  if (hwcap2 & 0x00800000ul)  // PPC_FEATURE2_ARCH_3_00
    T.enableExt({"isa3"});
  if (hwcap2 & 0x00040000ul)  // PPC_FEATURE2_ARCH_3_1
    T.enableExt({"isa31"});
#elif defined(__powerpc__) && defined(__linux__)
  (void)allowWide;
  if (getauxval(AT_HWCAP) & 0x10000000ul)  // PPC_FEATURE_HAS_ALTIVEC
    T.enableExt({"altivec"});
#elif defined(__riscv)
  (void)allowWide;
#ifdef __linux__
  // riscv_hwprobe (Linux 6.4): RISCV_HWPROBE_KEY_IMA_EXT_0, what all harts have
  static const struct {
    const char* name;
    u8 bit;
  } exts[] = {{"zba", 3}, {"zbb", 4}, {"zbs", 5}, {"zbc", 7}, {"zfh", 27}, {"zfhmin", 28}, {"zfa", 32}, {"zicond", 35}, {"zcb", 44}};
  struct {
    int64_t key;
    uint64_t value;
  } probe = {4, 0};
  if (!syscall(258, &probe, 1, 0, nullptr, 0) && probe.key == 4)
    for (auto& e : exts)
      if (probe.value >> e.bit & 1)
        T.enableExt({e.name});
#endif
#if __riscv_xlen == 32
  // RV32's baseline extensions (baseExts) are options: those of the host
#if defined(__riscv_mul)
  T.enableExt({"m"});
#endif
#if defined(__riscv_atomic)
  T.enableExt({"a"});
#endif
#if defined(__riscv_flen) && __riscv_flen >= 32
  T.enableExt({"f"});
#endif
#if defined(__riscv_flen) && __riscv_flen >= 64
  T.enableExt({"d"});
#endif
#endif
#elif defined(__arm__) && defined(__ARM_ARCH) && __ARM_ARCH < 7
  (void)allowWide;
  T.enableExt({"v6"});
#elif defined(__arm__) && defined(__linux__)
  (void)allowWide;
  const unsigned long hwcap = getauxval(AT_HWCAP);
  if (hwcap & (1u << 12))  // HWCAP_NEON
    T.enableExt({"neon"});
  if (hwcap & (1u << 16))  // HWCAP_VFPv4
    T.enableExt({"vfpv4"});
  if (hwcap & (1u << 17))  // HWCAP_IDIVA
    T.enableExt({"idiv"});
#elif defined(__sparc__) && !defined(__arch64__) && !defined(__sparcv9) && (defined(__sparc_v8__) || defined(__sparcv8))
  (void)allowWide;
  T.enableExt({"v8"});
#else
  (void)T;
  (void)allowWide;
#endif
}

// GDB JIT interface, the names and layout are fixed by gdb
extern "C" {
struct jit_code_entry {
  jit_code_entry* next_entry;
  jit_code_entry* prev_entry;
  const char* symfile_addr;
  uint64_t symfile_size;
};
struct jit_descriptor {
  uint32_t version;
  uint32_t action_flag;
  jit_code_entry* relevant_entry;
  jit_code_entry* first_entry;
};
enum { JIT_NOACTION = 0,
       JIT_REGISTER_FN,
       JIT_UNREGISTER_FN };
jit_descriptor __jit_debug_descriptor = {1, JIT_NOACTION, nullptr, nullptr};
#ifdef _MSC_VER
__declspec(noinline) void __jit_debug_register_code() {}
#else
void __attribute__((noinline)) __jit_debug_register_code() { __asm__ volatile("" ::: "memory"); }
#endif
}

// written code visible to instruction fetch; IA-64 needs fc.i per line
// (32 bytes at least) and sync.i, srlz.i: __builtin___clear_cache compiles
// to nothing there
static void flushCode(u8* p, u64 n) {
#if defined(__ia64__)
  for (u64 k = 0; k < n; k += 32)
    __asm__ volatile("fc.i %0" ::"r"(p + k) : "memory");
  __asm__ volatile(";;\n\tsync.i\n\t;;\n\tsrlz.i\n\t;;" ::: "memory");
#elif (defined(__APPLE__) && !defined(__x86_64__)) || defined(__AMIGA__)
  sys_icache_invalidate(p, n);
#else
  __builtin___clear_cache((char*)p, (char*)p + n);
#endif
}

struct SpinLock {
  std::atomic_flag& f;
  explicit SpinLock(std::atomic_flag& l) : f(l) {
    while (f.test_and_set(std::memory_order_acquire)) {
#if defined(__x86_64__) || defined(__i386__)
      __builtin_ia32_pause();
#elif defined(__aarch64__)
      __asm__ volatile("yield");
#endif
    }
  }
  ~SpinLock() { f.clear(std::memory_order_release); }
};
static std::atomic_flag jitDebugLock = ATOMIC_FLAG_INIT;

static void gdbNotify(jit_code_entry* e, u32 action) {
  __jit_debug_descriptor.relevant_entry = e;
  __jit_debug_descriptor.action_flag = action;
  __jit_debug_register_code();
  __jit_debug_descriptor.action_flag = JIT_NOACTION;
}

#ifdef _WIN32
extern "C" {
__declspec(dllimport) void* __stdcall LoadLibraryA(const char*);
__declspec(dllimport) void* __stdcall GetProcAddress(void*, const char*);
#ifdef _WIN64
__declspec(dllimport) unsigned char __stdcall RtlAddFunctionTable(void*, unsigned long, unsigned long long);
__declspec(dllimport) unsigned char __stdcall RtlDeleteFunctionTable(void*);
#endif
}
#endif

#ifdef JIT_IMPORTS
static void* libraryFunction(const char* lib, const char* name) {
#ifdef _WIN32
  void* h = LoadLibraryA(lib);
  return h ? GetProcAddress(h, name) : nullptr;
#else
  void* h = dlopen(lib, RTLD_NOW | RTLD_LOCAL);
  return h ? dlsym(h, name) : nullptr;
#endif
}

#endif

// the address words at iat of the imported functions the code refers to
// ("dll!function"), as the system's loader fills an image's
static void placeImports(Obj& o, u8* iat) {
  o.iatSlot.resize(o.imports.n);
  for (u32 k = 0; k < o.imports.n; k++)
    o.iatSlot[k] = (u32)sizeof(void*) * k;
#ifdef JIT_IMPORTS
  Vec<u8> used;
  used.resize(o.imports.n);
  for (const Reloc& r : o.relocs)
    if (r.skind == RS_IMPORT)
      used[r.sym] = 1;
  for (u32 k = 0; k < o.imports.n; k++)
    if (used[k]) {
      std::string_view n(S(o.imports[k]));
      size_t bang = n.find('!');
      if (bang == std::string_view::npos)
        fatal("%s: invalid import name (missing '!')", n.data());
      StrBuf dllName;
      dllName.put(svSub(n, 0, bang));
      void* f = libraryFunction(dllName.c_str(), n.data() + bang + 1);
      if (!f)
        fatal("%s: this system has no such function", n.data());
      memcpy(iat + sizeof f * k, &f, sizeof f);
    }
#else
  (void)iat;
  if (o.imports.n)
    fatal("%s: --jit cannot call functions of shared libraries on this system", S(o.imports[0]));
#endif
}

#ifdef TLS_BLOCKS
// a word of each thread; ended gets what a thread that ends has in it
#ifdef _WIN32
#define THREAD_CALL __stdcall
#define BLOCK_CALL __cdecl  // what compile.cc calls it by, rivr's default another
extern "C" {
__declspec(dllimport) unsigned long __stdcall TlsAlloc();
__declspec(dllimport) int __stdcall TlsFree(unsigned long);
__declspec(dllimport) void* __stdcall TlsGetValue(unsigned long);
__declspec(dllimport) int __stdcall TlsSetValue(unsigned long, void*);
__declspec(dllimport) unsigned long __stdcall GetLastError();
__declspec(dllimport) void __stdcall SetLastError(unsigned long);
}
struct ThreadWord {
  unsigned long key = ~0ul;
  int(__stdcall* release)(unsigned long) = TlsFree;
  void*(__stdcall* read)(unsigned long) = TlsGetValue;
  int(__stdcall* write)(unsigned long, void*) = TlsSetValue;
  template <class F>
  static bool find(F& f, const char* name) {
    void* p = GetProcAddress(LoadLibraryA("kernel32.dll"), name);
    memcpy(&f, &p, sizeof f);
    return p;
  }
  // before Vista, without fiber-local storage, no thread's end is noticed
  bool create(void(__stdcall* ended)(void*)) {
    unsigned long(__stdcall * alloc)(void(__stdcall*)(void*));
    if (find(alloc, "FlsAlloc"))
      key = find(release, "FlsFree") && find(read, "FlsGetValue") && find(write, "FlsSetValue") ? alloc(ended) : ~0ul;
    else
      key = TlsAlloc();
    return key != ~0ul;
  }
  void* get() const {
    const unsigned long e = GetLastError();  // the program's, which read changes
    void* p = read(key);
    SetLastError(e);
    return p;
  }
  bool set(void* p) const { return write(key, p); }
  void drop() const { release(key); }
};
#else
#define THREAD_CALL
#define BLOCK_CALL
struct ThreadWord {
  pthread_key_t key;
  bool create(void (*ended)(void*)) { return !pthread_key_create(&key, ended); }
  void* get() const { return pthread_getspecific(key); }
  bool set(void* p) const { return !pthread_setspecific(key, p); }
  void drop() const { pthread_key_delete(key); }
};
#endif

// the blocks of a program's thread-local variables, each in front of it its
// links: a thread frees its own when it ends, the image those that are left
struct TlsBlock {
  TlsBlock *next, *prev;
  struct TlsState* owner;
  void* at;  // the allocation
};
struct TlsState {
  ThreadWord word;
  std::atomic_flag lock = ATOMIC_FLAG_INIT;
  TlsBlock* blocks = nullptr;

  TlsState() {
    if (!word.create(ended))
      fatal("no key left for the thread-local variables of JIT code");
  }
  ~TlsState() {
    word.drop();
    while (lock.test_and_set(std::memory_order_acquire)) {
    }
    while (TlsBlock* b = blocks) {
      blocks = b->next;
      free(b->at);
    }
    lock.clear(std::memory_order_release);
  }
  static void THREAD_CALL ended(void* p) {
    TlsBlock* b = (TlsBlock*)p - 1;
    {
      SpinLock hold(b->owner->lock);
      (b->prev ? b->prev->next : b->owner->blocks) = b->next;
      if (b->next)
        b->next->prev = b->prev;
    }
    free(b->at);
  }
  void* add(const JitTls* t) {
    const u64 align = std::max<u64>(t->align, alignof(TlsBlock));
    void* at = malloc((size_t)(sizeof(TlsBlock) + align + t->size));
    if (!at)
      fatal("no memory for the thread-local variables of JIT code");
    u8* v = (u8*)alignUp((u64)(uintptr_t)at + sizeof(TlsBlock), align);
    if (t->filled)
      memcpy(v, t->init, t->filled);
    memset(v + t->filled, 0, t->size - t->filled);
    TlsBlock* b = (TlsBlock*)v - 1;
    b->prev = nullptr;
    b->owner = this;
    b->at = at;
    {
      SpinLock hold(lock);
      b->next = blocks;
      if (blocks)
        blocks->prev = b;
      blocks = b;
    }
    if (!word.set(v))
      fatal("no memory for the thread-local variables of JIT code");
    return v;
  }
};
static void* BLOCK_CALL tlsBlock(const JitTls* t) {
  TlsState* s = (TlsState*)t->state;
  void* p = s->word.get();
  return p ? p : s->add(t);
}
#endif

void JitSymTable::clear() {
  syms.clear();
  keys.clear();
  buckets.clear();
  mask = 0;
}

void JitSymTable::reserve(u32 n) {
  syms.reserve(n);
  keys.reserve(n);
  if (n * 2 > buckets.n) {
    u32 cap = 16;
    while (cap < n * 2)
      cap <<= 1;
    buckets.assign(cap, 0);
    mask = cap - 1;
    for (u32 i = 0; i < keys.n; i++) {
      u32 h = (keys[i] * 2654435761u) & mask;
      while (buckets[h])
        h = (h + 1) & mask;
      buckets[h] = i + 1;
    }
  }
}

void JitSymTable::add(const char* name, void* addr, bool fixed) {
  if (!name)
    return;
  Sym sym = strtab.intern(name);
  if (buckets.n) {
    u32 h = (sym * 2654435761u) & mask;
    while (buckets[h]) {
      if (keys[buckets[h] - 1] == sym)
        return;  // first wins
      h = (h + 1) & mask;
    }
  }
  u32 idx = syms.n;
  syms.push(JitSym{name, addr, fixed});
  keys.push(sym);
  if ((syms.n + 1) * 2 > buckets.n) {
    u32 cap = buckets.n ? buckets.n * 2 : 32;
    buckets.assign(cap, 0);
    mask = cap - 1;
    for (u32 i = 0; i < keys.n; i++) {
      u32 h = (keys[i] * 2654435761u) & mask;
      while (buckets[h])
        h = (h + 1) & mask;
      buckets[h] = i + 1;
    }
  } else {
    u32 h = (sym * 2654435761u) & mask;
    while (buckets[h])
      h = (h + 1) & mask;
    buckets[h] = idx + 1;
  }
}

void JitSymTable::build(const Vec<JitSym>& from) {
  clear();
  if (!from.n)
    return;
  reserve(from.n);
  for (const JitSym& s : from)
    add(s.name, s.addr, s.fixed);
}

const JitSym* JitSymTable::find(Sym sym) const {
  if (!buckets.n)
    return nullptr;
  for (u32 h = (sym * 2654435761u) & mask; buckets[h]; h = (h + 1) & mask)
    if (keys[buckets[h] - 1] == sym)
      return &syms[buckets[h] - 1];
  return nullptr;
}

const JitSym* JitSymTable::find(const char* name) const {
  return name && buckets.n ? find(strtab.intern(name)) : nullptr;
}

// Host symbol lookup: checks optional per-bundle Vec<JitSym> (first wins, O(N) hashed when
// worthwhile) and optional reusable pre-hashed JitSymTable (O(1) by Sym, zero rebuild).
struct HostSyms {
  const Vec<JitSym>* raw = nullptr;
  const JitSymTable* tab = nullptr;
  Vec<u32> buckets;  // open addressing: index + 1 into *raw (0 = empty)
  Vec<u32> hashes;
  u32 mask = 0;

  static u32 fnvHash(std::string_view sv) {
    u32 h = 2166136261u;
    for (char c : sv)
      h = (h ^ (u8)c) * 16777619u;
    return h;
  }

  HostSyms(const Vec<JitSym>* from, const JitSymTable* prebuilt, u32 nQueries) : raw(from), tab(prebuilt) {
    if (!from || from->n <= 16 || nQueries <= 2)
      return;
    u32 cap = 32;
    while (cap < from->n * 2)
      cap <<= 1;
    buckets.assign(cap, 0);
    hashes.resize(from->n);
    mask = cap - 1;
    for (u32 i = 0; i < from->n; i++) {
      const char* name = (*from)[i].name;
      if (!name)
        continue;
      std::string_view sv(name);
      u32 h = fnvHash(sv);
      hashes[i] = h;
      for (u32 b = h & mask;; b = (b + 1) & mask) {
        u32 cur = buckets[b];
        if (!cur) {
          buckets[b] = i + 1;
          break;
        }
        if (hashes[cur - 1] == h && std::string_view((*from)[cur - 1].name) == sv)
          break;  // first wins
      }
    }
  }
  const JitSym* find(Sym sym, const char* name) const {
    if (raw && raw->n) {
      std::string_view sv(name);
      if (buckets.n) {
        u32 h = fnvHash(sv);
        for (u32 b = h & mask;; b = (b + 1) & mask) {
          u32 cur = buckets[b];
          if (!cur)
            break;
          if (hashes[cur - 1] == h && std::string_view((*raw)[cur - 1].name) == sv)
            return &(*raw)[cur - 1];
        }
      } else {
        for (const JitSym& s : *raw)
          if (s.name && std::string_view(s.name) == sv)
            return &s;
      }
    }
    return tab ? tab->find(sym) : nullptr;
  }
};

static void* resolveExt(const HostSyms& hostSyms, const Vec<void*>& libs, Sym sym, bool weak = false) {
  const char* name = S(sym);
#ifdef TLS_BLOCKS
  if (std::string_view(name) == JIT_TLS_BLOCK)
    return (void*)tlsBlock;
#endif
  if (const JitSym* s = hostSyms.find(sym, name); s && s->addr)
    return s->addr;
  if (const HostHelper* h = hostHelper(name))  // libgcc's pass floats in integer registers on ARM
    return h->addr;
#if !defined(_WIN32) && !defined(RIVR_NO_DLOPEN)
  for (void* h : libs)
    if (void* p = dlsym(h, name))
      return p;
  if (void* p = dlsym(RTLD_DEFAULT, name))
    return p;
#else
  (void)libs;
#endif
  if (weak)
    return nullptr;
  fatal("%s: undefined external symbol in JIT", name);
}

// Lock-free sorted snapshot table of dual-mapped RX -> RW regions for O(log N) patch lookup
struct JitDualMapEntry {
  uintptr_t rxBase;
  uintptr_t rxEnd;
  u8* rwBase;
};
struct JitDualMapTable {
  u32 n;
  JitDualMapTable* prev;
  JitDualMapEntry entries[1];
};
static std::atomic_flag jitDualMapLock = ATOMIC_FLAG_INIT;
static std::atomic<JitDualMapTable*> jitDualMapTable{nullptr};

static struct JitDualMapCleanup {
  ~JitDualMapCleanup() {
    JitDualMapTable* t = jitDualMapTable.exchange(nullptr, std::memory_order_acq_rel);
    while (t) {
      JitDualMapTable* prev = t->prev;
      free(t);
      t = prev;
    }
  }
} jitDualMapCleanup;

static JitDualMapTable* allocDualMapTable(u32 n) {
  size_t bytes = offsetof(JitDualMapTable, entries) + (size_t)(n ? n : 1) * sizeof(JitDualMapEntry);
  JitDualMapTable* t = (JitDualMapTable*)malloc(bytes);
  if (!t)
    fatal("out of memory");
  t->n = n;
  t->prev = nullptr;
  return t;
}

#ifdef MFD_CLOEXEC
static void registerDualMap(u8* rxBase, u8* rwBase, u64 size) {
  uintptr_t rx = (uintptr_t)rxBase;
  SpinLock hold(jitDualMapLock);
  JitDualMapTable* old = jitDualMapTable.load(std::memory_order_relaxed);
  u32 n = old ? old->n : 0;
  JitDualMapTable* nt = allocDualMapTable(n + 1);
  u32 pos = 0;
  while (pos < n && old->entries[pos].rxBase < rx) {
    nt->entries[pos] = old->entries[pos];
    pos++;
  }
  nt->entries[pos] = JitDualMapEntry{rx, rx + (uintptr_t)size, rwBase};
  for (u32 i = pos; i < n; i++)
    nt->entries[i + 1] = old->entries[i];
  nt->prev = old;
  jitDualMapTable.store(nt, std::memory_order_release);
}
#endif

static void unregisterDualMap(u8* rxBase, u8* rwBase) {
  uintptr_t rx = (uintptr_t)rxBase;
  SpinLock hold(jitDualMapLock);
  JitDualMapTable* old = jitDualMapTable.load(std::memory_order_relaxed);
  if (!old || !old->n)
    return;
  u32 found = old->n;
  for (u32 i = 0; i < old->n; i++)
    if (old->entries[i].rxBase == rx && old->entries[i].rwBase == rwBase) {
      found = i;
      break;
    }
  if (found == old->n)
    return;
  JitDualMapTable* nt = allocDualMapTable(old->n - 1);
  for (u32 i = 0, w = 0; i < old->n; i++)
    if (i != found)
      nt->entries[w++] = old->entries[i];
  nt->prev = old;
  jitDualMapTable.store(nt, std::memory_order_release);
}

static void* lookupDualMapRw(const void* rx) {
  const JitDualMapTable* t = jitDualMapTable.load(std::memory_order_acquire);
  if (!t || !t->n)
    return nullptr;
  uintptr_t a = (uintptr_t)rx;
  u32 lo = 0, hi = t->n;
  while (lo < hi) {
    u32 mid = lo + (hi - lo) / 2;
    if (t->entries[mid].rxEnd <= a)
      lo = mid + 1;
    else
      hi = mid;
  }
  if (lo < t->n && a >= t->entries[lo].rxBase && a < t->entries[lo].rxEnd)
    return t->entries[lo].rwBase + (a - t->entries[lo].rxBase);
  return nullptr;
}

JitCodeCache::~JitCodeCache() {
  if (live) {
    live->alive.store(false, std::memory_order_release);
    if (live->refs.fetch_sub(1, std::memory_order_acq_rel) == 1)
      delete live;
    live = nullptr;
  }
  for (const Chunk& c : chunks) {
    if (c.rwBase) {
      unregisterDualMap(c.base, c.rwBase);
      munmap(c.rwBase, c.size);
    }
    if (c.base)
      munmap(c.base, c.size);
  }
}

static u64 hostPageSize() {
#if defined(__STDC_HOSTED__) && __STDC_HOSTED__
  static std::atomic<u64> cached{0};
  u64 p = cached.load(std::memory_order_relaxed);
  if (!p) {
    p = (u64)sysconf(_SC_PAGESIZE);
    cached.store(p, std::memory_order_relaxed);
  }
  return p;
#else
  return (u64)sysconf(_SC_PAGESIZE);
#endif
}

static void* mapNearText(u64 sz, int prot, int flags, int fd) {
  void* p = MAP_FAILED;
#if defined(__x86_64__) && defined(__linux__)
  // Probe near host .text (above brk, within +/-1 GB) so direct rel32 calls reach both
  // host VM runtime helpers and sibling JitCodeCache chunks with zero PLT/GOT indirection.
  static std::atomic<u64> hintSlot{0};
  const uintptr_t anchor = alignUp((uintptr_t)(void*)&jitPatchRel32, 1ull << 21);
  const u64 stride = alignUp(std::max<u64>(16ull << 20, sz), 16ull << 20);
  const u64 maxSlots = ((960ull - 256ull) << 20) / stride * 2ull;
  auto inRange = [&](void* addr) {
    i64 d = (i64)(uintptr_t)addr - (i64)anchor;
    return d >= -(1ll << 30) && d <= (1ll << 30);
  };
  for (u32 attempt = 0; attempt < 48 && maxSlots && p == MAP_FAILED; attempt++) {
    u64 slot = hintSlot.fetch_add(1, std::memory_order_relaxed) % maxSlots;
    u64 off = (256ull << 20) + (slot >> 1) * stride;
    uintptr_t hint = (slot & 1) ? (anchor > off + (16ull << 20) ? anchor - off : 0) : anchor + off;
    if (!hint)
      continue;
#ifdef MAP_FIXED_NOREPLACE
    void* q = mmap((void*)hint, sz, prot, flags | MAP_FIXED_NOREPLACE, fd, 0);
#else
    void* q = mmap((void*)hint, sz, prot, flags, fd, 0);
#endif
    if (q != MAP_FAILED) {
      if (inRange(q))
        p = q;
      else
        munmap(q, sz);
    }
  }
#endif
  if (p == MAP_FAILED)
    p = mmap(nullptr, sz, prot, flags, fd, 0);
  return p;
}

u8* JitCodeCache::reserve(u64 bytes, u8** outRw) {
  u64 need = alignUp(bytes, 64);
  if (chunks.n) {
    Chunk& c = chunks.back();
    // A single mapping is made writable during emission. Do not remove execute
    // permission from a page containing an already published function.
    u64 at = alignUp(c.used, c.rwBase ? 64 : hostPageSize());
    if (at + need <= c.size) {
      if (outRw)
        *outRw = c.rwBase ? (c.rwBase + at) : nullptr;
      return c.base + at;
    }
  }
  u64 page = hostPageSize();
  u64 sz = alignUp(std::max(chunkBytes, need), page);
#ifdef MFD_CLOEXEC
  // Strict W^X via dual-mapped memfd: permanent RX alias near .text + separate RW alias.
  // Never maps RWX pages and remains thread-safe for concurrent async JIT compilation.
  int fd = memfd_create("rivr-jit", MFD_CLOEXEC);
  if (fd >= 0) {
    if (ftruncate(fd, (off_t)sz) == 0) {
      void* rx = mapNearText(sz, PROT_READ | PROT_EXEC, MAP_SHARED, fd);
      void* rw = (rx != MAP_FAILED) ? mmap(nullptr, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
      close(fd);
      if (rx != MAP_FAILED && rw != MAP_FAILED) {
        registerDualMap((u8*)rx, (u8*)rw, sz);
        chunks.push(Chunk{(u8*)rx, (u8*)rw, sz, 0});
        hintBase.store((u8*)rx, std::memory_order_release);
        if (outRw)
          *outRw = (u8*)rw;
        return (u8*)rx;
      }
      if (rx != MAP_FAILED)
        munmap(rx, sz);
      if (rw != MAP_FAILED)
        munmap(rw, sz);
    } else {
      close(fd);
    }
  }
#endif
  // Strict W^X fallback: map RW (never RWX); JitImage::load/patch flip RW <-> RX around writes.
  void* p = mapNearText(sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1);
  if (p == MAP_FAILED) {
    lock.clear(std::memory_order_release);
    fatal("cannot map %llu bytes for JIT code cache", (unsigned long long)sz);
  }
  chunks.push(Chunk{(u8*)p, nullptr, sz, 0});
  hintBase.store((u8*)p, std::memory_order_release);
  if (outRw)
    *outRw = nullptr;
  return (u8*)p;
}

void JitCodeCache::commit(u64 bytes) {
  Chunk& c = chunks.back();
  c.used = alignUp(c.used, c.rwBase ? 64 : hostPageSize()) + alignUp(bytes, 64);
}

u8* JitCodeCache::ensureHintBase(u64 estBytes) {
  if (u8* h = hintBase.load(std::memory_order_acquire))
    return h;
  SpinLock hold(lock);
  if (chunks.n) {
    hintBase.store(chunks.back().base, std::memory_order_release);
    return chunks.back().base;
  }
  reserve(estBytes);
  return chunks.back().base;
}

u8* JitCodeCache::alloc(u64 bytes, u8** outRw, u64* outSize) {
  u64 page = hostPageSize();
  u64 req = std::max<u64>(bytes, 64);
  u32 best = ~0u;
  u64 bestNeed = 0;
  for (u32 i = 0; i < freeList.n; i++) {
    const FreeBlock& fb = freeList[i];
    u64 need = fb.rwBase ? alignUp(req, 64) : alignUp(req, page);
    if (fb.size >= need && (best == ~0u || fb.size < freeList[best].size)) {
      best = i;
      bestNeed = need;
      if (fb.size == need)
        break;
    }
  }
  if (best != ~0u) {
    FreeBlock fb = freeList[best];
    u64 minSplit = fb.rwBase ? 64 : page;
    u64 rem = fb.size - bestNeed;
    if (rem >= minSplit) {
      freeList[best].base += bestNeed;
      if (freeList[best].rwBase)
        freeList[best].rwBase += bestNeed;
      freeList[best].size = rem;
      if (outSize)
        *outSize = bestNeed;
    } else {
      freeList.erase(best);
      if (outSize)
        *outSize = fb.size;
    }
    if (outRw)
      *outRw = fb.rwBase;
    return fb.base;
  }
  u8* dst = reserve(req, outRw);
  Chunk& c = chunks.back();
  u64 al = c.rwBase ? 64 : page;
  u64 at = alignUp(c.used, al);
  u64 need = alignUp(req, al);
  c.used = at + need;
  if (outSize)
    *outSize = need;
  return dst;
}

void JitCodeCache::release(u8* rx, u8* rw, u64 bytes) {
  if (!rx || !bytes)
    return;
  SpinLock hold(lock);
  u32 ci = ~0u;
  uintptr_t a = (uintptr_t)rx;
  for (u32 k = 0; k < chunks.n; k++) {
    uintptr_t b = (uintptr_t)chunks[k].base;
    if (a >= b && a + bytes <= b + chunks[k].size) {
      ci = k;
      break;
    }
  }
  if (ci == ~0u)
    return;
  Chunk& ch = chunks[ci];
  uintptr_t chLo = (uintptr_t)ch.base, chHi = chLo + ch.size;
  u32 lo = 0, hi = freeList.n;
  while (lo < hi) {
    u32 mid = lo + (hi - lo) / 2;
    if (freeList[mid].base < rx)
      lo = mid + 1;
    else
      hi = mid;
  }
  FreeBlock blk{rx, rw, bytes};
  bool mergedPrev = false;
  if (lo > 0) {
    FreeBlock& prev = freeList[lo - 1];
    if ((uintptr_t)prev.base >= chLo && prev.base + prev.size == blk.base &&
        (!prev.rwBase ? !blk.rwBase : (prev.rwBase + prev.size == blk.rwBase))) {
      prev.size += blk.size;
      lo--;
      mergedPrev = true;
    }
  }
  if (!mergedPrev)
    freeList.insert(lo, blk);
  if (lo + 1 < freeList.n) {
    FreeBlock& cur = freeList[lo];
    FreeBlock& next = freeList[lo + 1];
    if ((uintptr_t)(next.base + next.size) <= chHi && cur.base + cur.size == next.base &&
        (!cur.rwBase ? !next.rwBase : (cur.rwBase + cur.size == next.rwBase))) {
      cur.size += next.size;
      freeList.erase(lo + 1);
    }
  }
  FreeBlock& cur = freeList[lo];
  if (cur.base + cur.size == ch.base + ch.used) {
    ch.used = (u64)(cur.base - ch.base);
    freeList.erase(lo);
    // Unmap completely idle older chunks while keeping the active tail chunk warm
    if (ch.used == 0 && chunks.n > 1 && ci + 1 < chunks.n) {
      if (ch.rwBase) {
        unregisterDualMap(ch.base, ch.rwBase);
        munmap(ch.rwBase, ch.size);
      }
      munmap(ch.base, ch.size);
      chunks.erase(ci);
    }
  }
}

u8* JitCodeCache::rwFor(const void* rx) const {
  uintptr_t a = (uintptr_t)rx;
  for (const Chunk& c : chunks) {
    uintptr_t b = (uintptr_t)c.base;
    if (c.rwBase && a >= b && a < b + c.size)
      return c.rwBase + (a - b);
  }
  return nullptr;
}

void JitImage::load(Obj& o, ObjTarget& T, bool debug, const Vec<const char*>* needed, const Vec<JitSym>* hostSyms,
                    JitCodeCache* cache, const JitSymTable* symTab) {
  if (base)
    fatal("internal: JitImage already loaded");
  if (hasTlsData(o))
    fatal("TLS is not supported in JIT (%s)", T.name);

#ifdef TLS_BLOCKS
  for (u32 g = 0; g < o.dataName.n; g++)
    if (o.dataSec[g] == Global::DATA && std::string_view(S(o.dataName[g])) == JIT_TLS) {
      u8* p = o.data.p + o.dataOff[g];
      JitTls t;
      memcpy(&t, p, sizeof t);
      t.state = tls = new TlsState;
      memcpy(p, &t, sizeof t);
    }
#endif

  // collect undefined external functions (PLT stubs or direct rel32) and data (resolved via dlsym)
  Vec<u32> extFns;
  Vec<void*> extFnAddrs, extWords, directExt;
  bool hasExtWords = false;
  u32 pltBase = 0, pltEnt = pltStubSize(T);
  const u32 gotEnt = T.wordBits() / 8;  // the stubs jump through registers' words (x32)
  bool useCache = cache && !o.imports.n && !T.pe && !debug && o.ehSyms < 0 && !o.data.n && !o.bss && imagePage(o, 64) == 64;
#if defined(_WIN32) || (defined(__APPLE__) && defined(__aarch64__))
  useCache = false;
#endif
  u8* cacheDst = nullptr;
  u8* cacheRw = nullptr;
  u64 bssAl = sectAlign(o, Global::BSS, SECT_ALIGN);
  Vec<i32> fnSlot;
  Vec<u32> extSyms;
  Vec<u8> slotForced, slotFixed;
  // a word of an external datum's or function's address, not of the stub's
  auto extWord = [&](const DataReloc& r) {
    return r.skind == RS_DATA ? o.dataSec[r.sym] == Global::NONE : o.importWords && r.skind == RS_FUNC && !o.funcs[r.sym].emitted;
  };
  auto collectExt = [&]() {
    // Open-addressing hash map from Sym -> extFns slot + 1 (0 = empty)
    Vec<Sym> htKey;
    Vec<u32> htVal;
    u32 htMask = 0;
    auto htRehash = [&](u32 cap) {
      Vec<Sym> nk;
      Vec<u32> nv;
      nk.assign(cap, 0);
      nv.assign(cap, 0);
      u32 mask = cap - 1;
      for (u32 i = 0; i < htVal.n; i++)
        if (htVal[i]) {
          u32 h = (htKey[i] * 2654435761u) & mask;
          while (nv[h])
            h = (h + 1) & mask;
          nk[h] = htKey[i];
          nv[h] = htVal[i];
        }
      htKey = std::move(nk);
      htVal = std::move(nv);
      htMask = mask;
    };
    fnSlot.assign(o.funcs.n, -1);
    auto addFn = [&](u8 skind, u32 sym, bool forcePlt) {
      if ((skind != RS_FUNC && skind != RS_FDESC) || o.funcs[sym].emitted)
        return;
      bool forced = forcePlt || skind == RS_FDESC;
      if (fnSlot[sym] >= 0) {
        if (forced)
          slotForced[(u32)fnSlot[sym]] = 1;
        return;
      }
      Sym nm = o.funcs[sym].name;
      i32 found = -1;
      if (htVal.n) {
        u32 h = (nm * 2654435761u) & htMask;
        while (htVal[h]) {
          if (htKey[h] == nm) {
            found = (i32)(htVal[h] - 1);
            break;
          }
          h = (h + 1) & htMask;
        }
      }
      if (found >= 0) {
        fnSlot[sym] = found;
        extSyms.push(sym);
        if (forced)
          slotForced[(u32)found] = 1;
        return;
      }
      u32 slot = extFns.n;
      fnSlot[sym] = (i32)slot;
      extSyms.push(sym);
      extFns.push(sym);
      slotForced.push(forced ? 1 : 0);
      if ((extFns.n + 1) * 2 > htVal.n)
        htRehash(htVal.n ? htVal.n * 2 : 16);
      u32 h = (nm * 2654435761u) & htMask;
      while (htVal[h])
        h = (h + 1) & htMask;
      htKey[h] = nm;
      htVal[h] = slot + 1;
    };
    for (const Reloc& r : o.relocs) {
      if (r.skind == RS_DATA && o.dataSec[r.sym] == Global::NONE)
        fatal("target '%s': direct code reference to undefined external data '%s' is not supported in JIT",
              T.name, S(o.dataName[r.sym]));
      addFn(r.skind, r.sym, false);
    }
    for (const DataReloc& r : o.dataRelocs)
      if (extWord(r))
        hasExtWords = true;
      else
        addFn(r.skind, r.sym, true);
    if (!extFns.n && !hasExtWords)
      return;
#if !defined(_WIN32) && !defined(RIVR_NO_DLOPEN)
    if (needed)
      for (const char* lib : *needed) {
        void* h = dlopen(lib, RTLD_NOW | RTLD_LOCAL);
        if (!h)
          fatal("cannot load '%s': %s", lib, dlerror());
        dlHandles.push(h);
      }
#else
    (void)needed;
#endif
    u32 nQueries = extFns.n + (hasExtWords ? o.dataRelocs.n : 0u);
    const HostSyms host(hostSyms, symTab, nQueries);
    extFnAddrs.resize(extFns.n);
    slotFixed.assign(extFns.n, 0);
    for (u32 k = 0; k < extFns.n; k++) {
      Sym sym = o.funcs[extFns[k]].name;
      extFnAddrs[k] = resolveExt(host, dlHandles, sym);
      if (const JitSym* s = host.find(sym, S(sym)))
        slotFixed[k] = s->fixed;
    }
    if (hasExtWords)
      for (const DataReloc& r : o.dataRelocs)
        extWords.push(!extWord(r)          ? nullptr
                      : r.skind == RS_DATA ? resolveExt(host, dlHandles, o.dataName[r.sym], o.dataExport[r.sym] == 2)
                                           : resolveExt(host, dlHandles, o.funcs[r.sym].name));
  };
  auto finishExtPlt = [&]() {
    // On x86-64 with a known code-cache base, calls of targets within +/-1 GB are direct. Those that can get another
    // target keep their stub, as that can be out of reach
    if (useCache && T.elfMachine == EM_X86_64 && extFns.n) {
      directExt.assign(o.funcs.n, nullptr);
      Vec<u32> keepFns;
      Vec<void*> keepAddrs;
      Vec<i32> newSlot;
      Vec<u8> isDirect;
      newSlot.assign(extFns.n, -1);
      isDirect.assign(extFns.n, 0);
      for (u32 k = 0; k < extFns.n; k++) {
        i64 dist = (i64)(uintptr_t)extFnAddrs[k] - (i64)(uintptr_t)cacheDst;
        if (!slotForced[k] && dist >= -(1ll << 30) && dist <= (1ll << 30)) {
          isDirect[k] = 1;
        }
        if (!isDirect[k] || !slotFixed[k]) {
          newSlot[k] = (i32)keepFns.n;
          keepFns.push(extFns[k]);
          keepAddrs.push(extFnAddrs[k]);
        }
      }
      for (u32 s : extSyms) {
        i32 k = fnSlot[s];
        if (isDirect[(u32)k])
          directExt[s] = extFnAddrs[(u32)k];
        fnSlot[s] = newSlot[(u32)k];
      }
      extFns = std::move(keepFns);
      extFnAddrs = std::move(keepAddrs);
    }
    if (extFns.n) {
      if (!pltEnt)
        fatal("target '%s': external function calls are not supported in JIT yet", T.name);
      pltBase = (u32)alignUp(o.text.n, 16);
      o.text.resize(pltBase + extFns.n * pltEnt);
      for (u32 s : extSyms)
        if (fnSlot[s] >= 0)
          o.funcs[s].off = pltBase + (u32)fnSlot[s] * pltEnt;
    }
  };
  collectExt();
  if (!useCache)
    finishExtPlt();

  auto patchExt = [&](u64 extGotVA, u8* extGotPtr) {
    if (directExt.n) {
      u64 wrap = T.ptrBits() == 32 ? 0xffffffffull : ~0ull;
      for (const Reloc& r : o.relocs)
        if (r.skind == RS_FUNC && r.sym < directExt.n && directExt[r.sym]) {
          const bool isBranch = r.off > 0 && (o.text[r.off - 1] == 0xE8 || o.text[r.off - 1] == 0xE9);
          const i32 slot = fnSlot[r.sym];
          if (!isBranch && slot >= 0)
            continue;  // only the stub can get another target
          T.applyReloc(o, r, L.textVA + r.off, ((u64)(uintptr_t)directExt[r.sym] + r.addend) & wrap);
          if (isBranch)
            extRel32.push(JitExtCall{o.funcs[r.sym].name, L.textVA + r.off - 1, slot >= 0 ? (u32)slot : JitExtCall::NO_SLOT});
        }
    }
    if (extFns.n) {
      stubVA = L.textVA + pltBase;
      stubSize = pltEnt;
      Vec<u8> stub;
      for (u32 k = 0; k < extFns.n; k++) {
        stub.n = 0;
        if (!emitPltStub(stub, T, L.textVA + pltBase + (u64)k * pltEnt, extGotVA + (u64)k * gotEnt))
          fatal("target '%s': external function calls are not supported in JIT yet", T.name);
        memcpy(o.text.p + pltBase + (u64)k * pltEnt, stub.p, stub.n);
        setN(extGotPtr + (u64)k * gotEnt, (u64)(uintptr_t)extFnAddrs[k], gotEnt, T.bigEndian);
        extGot.push(Pair<Sym, u64>{o.funcs[extFns[k]].name, (u64)(uintptr_t)(extGotPtr + (u64)k * gotEnt)});
      }
    }
    if (hasExtWords)
      for (u32 k = 0; k < o.dataRelocs.n; k++)
        if (const DataReloc& r = o.dataRelocs[k]; extWord(r)) {
          u64 S = (u64)(uintptr_t)extWords[k] + r.addend;
          Vec<u8>& sec = r.sect == Global::RELRO ? o.relro : r.sect == Global::TDATA ? o.tdata
                                                                                     : o.data;
          setN(sec.p + r.off, T.addrWord(S, r.skind), T.ptrBits() / 8, T.bigEndian);
        }
  };

#if defined(__APPLE__) && defined(__aarch64__)
  const u64 sysPage = hostPageSize(), dataPage = imagePage(o, sysPage);
  if (dataPage > sysPage)
    fatal("JIT: data aligned to %llu bytes, a page has %llu", (unsigned long long)dataPage, (unsigned long long)sysPage);
  u64 page = std::max(dataPage, T.pageSize);
  u64 roSize = alignUp(roBytes(o), page);
  u64 textSize = alignUp(o.text.n, page);
  u64 rwSize = alignUp(alignUp(o.data.n, bssAl) + o.bss, page);
  // Apple Silicon enforces W^X via MAP_JIT (text) + separate normal mapping (ro/rw data)
  size = textSize ? textSize : page;
  void* p = mmap(nullptr, size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_JIT, -1, 0);
  if (p == MAP_FAILED)
    fatal("cannot map %llu bytes for JIT code", (unsigned long long)size);
  base = (u8*)p;
  u64 extGotOff = roSize + rwSize;
  const u64 iatOff = extGotOff + (u64)gotEnt * extFns.n;
  u64 extGotSize = alignUp(iatOff + sizeof(void*) * o.imports.n, page) - extGotOff;
  dataSize = extGotOff + extGotSize;
  if (dataSize) {
    auto near = [&](void* dp) {
      i64 lo = (i64)((u64)(uintptr_t)dp - (u64)(uintptr_t)(base + size));
      i64 hi = (i64)((u64)(uintptr_t)dp + dataSize - (u64)(uintptr_t)base);
      return lo >= -(1ll << 32) && hi < (1ll << 32);
    };
    void* dp = mmap(base + size, dataSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (dp != MAP_FAILED && !near(dp)) {
      munmap(dp, dataSize);
      dp = (u64)(uintptr_t)base > dataSize
               ? mmap(base - dataSize, dataSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0)
               : MAP_FAILED;
    }
    if (dp == MAP_FAILED || !near(dp)) {
      if (dp != MAP_FAILED)
        munmap(dp, dataSize);
      fatal("cannot map %llu bytes for JIT data near code", (unsigned long long)dataSize);
    }
    dataBase = (u8*)dp;
  }
  u64 relroAl = sectAlign(o, Global::RELRO);
  L.textVA = (u64)(uintptr_t)base;
  L.roVA = dataBase ? (u64)(uintptr_t)dataBase : L.textVA + size;
  L.relroVA = L.roVA + alignUp(o.rodata.n, relroAl);
  L.dataVA = L.roVA + roSize;
  L.bssVA = alignUp(L.dataVA + o.data.n, bssAl);
  L.loadVA = L.roVA;
  L.iatVA = L.roVA + iatOff;
  placeImports(o, dataBase + iatOff);
  link(o, T, L);
  patchExt(L.roVA + extGotOff, dataBase + extGotOff);
  if (debug || o.ehSyms >= 0)
    buildElf(symfile, o, T, L, debug);
  if (o.ehSyms >= 0) {
    uintptr_t a = (uintptr_t)symfile.p;
    memcpy(&o.relro[(u32)o.ehSyms], &a, sizeof a);
  }
  pthread_jit_write_protect_np(0);
  if (o.text.n)
    memcpy(base, o.text.p, o.text.n);
  if (o.text.n)
    flushCode(base, o.text.n);
  pthread_jit_write_protect_np(1);
  if (o.rodata.n)
    memcpy(dataBase, o.rodata.p, o.rodata.n);
  if (o.relro.n)
    memcpy(dataBase + (L.relroVA - L.roVA), o.relro.p, o.relro.n);
  if (o.data.n)
    memcpy(dataBase + (L.dataVA - L.roVA), o.data.p, o.data.n);
  if ((roSize && mprotect(dataBase, roSize, PROT_READ)) ||
      (extGotSize && mprotect(dataBase + extGotOff, extGotSize, PROT_READ)))
    fatal("cannot protect JIT rodata");
#else
  if (useCache) {
    if (extFns.n && !pltEnt && T.elfMachine != EM_X86_64)
      fatal("target '%s': external function calls are not supported in JIT yet", T.name);
    u64 relroAl = sectAlign(o, Global::RELRO);
    u64 rSz = alignUp(roBytes(o), 64);
    u32 origTextN = o.text.n;
    Vec<u32> origExtFns;
    Vec<void*> origExtFnAddrs;
    Vec<i32> origFnSlot;
    u8* probeBase = nullptr;
    if (T.elfMachine == EM_X86_64 && extFns.n) {
      auto copyVec = [](auto& dst, const auto& src) {
        dst.resize(src.n);
        if (src.n)
          memcpy(dst.p, src.p, (size_t)src.n * sizeof(src.p[0]));
      };
      copyVec(origExtFns, extFns);
      copyVec(origExtFnAddrs, extFnAddrs);
      copyVec(origFnSlot, fnSlot);
      probeBase = cache->hintBase.load(std::memory_order_acquire);
      if (!probeBase) {
        u64 est = alignUp(origTextN + (u64)extFns.n * (pltEnt ? pltEnt : 16) + 64, 64) + rSz +
                  alignUp((u64)extFns.n * gotEnt, 64) + 256;
        probeBase = cache->ensureHintBase(est);
      }
    }
    u64 tSz = 0, gSz = 0, total = 0, allocSz = 0;
    for (u32 attempt = 0;; attempt++) {
      cacheDst = probeBase;
      finishExtPlt();
      tSz = alignUp(o.text.n, 64);
      gSz = alignUp((u64)gotEnt * extFns.n, 64);
      total = tSz + rSz + gSz;
      if (!total)
        total = 64;
      {
        SpinLock hold(cache->lock);
        cacheDst = cache->alloc(total, &cacheRw, &allocSz);
        if (!cache->live)
          cache->live = new JitCodeCache::LiveToken();
        cache->live->refs.fetch_add(1, std::memory_order_relaxed);
        cacheToken = cache->live;
      }
      bool rangeOk = true;
      if (T.elfMachine == EM_X86_64 && directExt.n && attempt == 0) {
        i64 shift = (i64)(uintptr_t)cacheDst - (i64)(uintptr_t)probeBase;
        if (shift < -(1ll << 29) || shift > (1ll << 29) || o.text.n > (1u << 28))
          rangeOk = false;
      }
      if (rangeOk)
        break;
      cache->release(cacheDst, cacheRw, allocSz);
      if (cacheToken->refs.fetch_sub(1, std::memory_order_acq_rel) == 1)
        delete cacheToken;
      cacheToken = nullptr;
      o.text.resize(origTextN);
      directExt.clear();
      extFns = std::move(origExtFns);
      extFnAddrs = std::move(origExtFnAddrs);
      fnSlot = std::move(origFnSlot);
      probeBase = cacheDst;
    }
    base = cacheDst;
    rwBase = cacheRw;
    size = total;
    fromCache = true;
    ownerCache = cache;
    cacheAllocSize = allocSz;
    L.loadVA = L.textVA = (u64)(uintptr_t)base;
    L.roVA = L.textVA + tSz;
    L.relroVA = L.roVA + alignUp(o.rodata.n, relroAl);
    L.dataVA = L.roVA + rSz;
    L.bssVA = L.dataVA;
    link(o, T, L);
    u64 extGotOff = tSz + rSz;
    u8* dst = rwBase ? rwBase : base;
    uintptr_t pStart = 0;
    size_t pSpan = 0;
    if (!rwBase) {
      u64 page = hostPageSize();
      pStart = (uintptr_t)base & ~(uintptr_t)(page - 1);
      uintptr_t pEnd = (uintptr_t)alignUp((u64)(uintptr_t)(base + total), page);
      pSpan = (size_t)(pEnd - pStart);
      if (mprotect((void*)pStart, pSpan, PROT_READ | PROT_WRITE) != 0)
        fatal("cannot unprotect JIT code cache for emission");
    }
    patchExt(L.textVA + extGotOff, dst + extGotOff);
    if (o.text.n)
      memcpy(dst, o.text.p, o.text.n);
    if (o.rodata.n)
      memcpy(dst + (L.roVA - L.textVA), o.rodata.p, o.rodata.n);
    if (o.relro.n)
      memcpy(dst + (L.relroVA - L.textVA), o.relro.p, o.relro.n);
    if (!rwBase) {
      if (o.text.n)
        flushCode(base, o.text.n);
      if (mprotect((void*)pStart, pSpan, PROT_READ | PROT_EXEC) != 0)
        fatal("cannot protect JIT code cache");
    } else if (o.text.n) {
      flushCode(dst, o.text.n);
      flushCode(base, o.text.n);
    }
    return;
  }
  const u64 sysPage = hostPageSize(), dataPage = imagePage(o, sysPage);
  u64 page = std::max(dataPage, T.pageSize);
  u64 roSize = alignUp(roBytes(o), page);
  u64 textSize = alignUp(o.text.n, page);
  u64 rwSize = alignUp(alignUp(o.data.n, bssAl) + o.bss, page);
  // writable and zeroed data stay read-write, the mapping is zeroed
  // Recompiled JS functions update their callers through extGot. Keep
  // these slots in writable data, before the read-only PE import and
  // unwind tables. The executable pages remain read-only.
  Vec<u8> xdata, pdata;
  u64 extGotOff = textSize + roSize + rwSize;
  u64 iatOff = alignUp(extGotOff + (u64)gotEnt * extFns.n, page);
  u64 xdataOff = alignUp(iatOff + sizeof(void*) * o.imports.n, 4), pdataOff = xdataOff;
  if (T.pe && T.is64) {
    buildUnwind(xdata, pdata, o, 0, (u32)xdataOff);
    pdataOff = alignUp(xdataOff + xdata.n, 4);
  }
  u64 auxSize = alignUp(pdataOff + pdata.n - iatOff, page);
  size = iatOff + auxSize;
  if (!size)
    size = page;
  slack = dataPage - sysPage;
  void* p = mmap(nullptr, size + slack, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (p == MAP_FAILED)
    fatal("cannot map %llu bytes for JIT code", (unsigned long long)size);
  lead = alignUp((u64)(uintptr_t)p, dataPage) - (u64)(uintptr_t)p;
  base = (u8*)p + lead;
  L = layoutAt(o, (u64)(uintptr_t)base, page);
  L.iatVA = (u64)(uintptr_t)base + iatOff;
  placeImports(o, base + iatOff);
  link(o, T, L);
  patchExt((u64)(uintptr_t)base + extGotOff, base + extGotOff);
  // the unwinder of a frame table names the frames from the image's symbols
  if (debug || o.ehSyms >= 0)
    buildElf(symfile, o, T, L, debug);
  if (o.ehSyms >= 0) {
    uintptr_t a = (uintptr_t)symfile.p;
    memcpy(&o.relro[(u32)o.ehSyms], &a, sizeof a);
  }
  if (o.text.n)
    memcpy(base, o.text.p, o.text.n);
  if (o.rodata.n)
    memcpy(base + (L.roVA - L.textVA), o.rodata.p, o.rodata.n);
  if (o.relro.n)
    memcpy(base + (L.relroVA - L.textVA), o.relro.p, o.relro.n);
  if (o.data.n)
    memcpy(base + (L.dataVA - L.textVA), o.data.p, o.data.n);
  if (xdata.n)
    memcpy(base + xdataOff, xdata.p, xdata.n);
  if (pdata.n)
    memcpy(base + pdataOff, pdata.p, pdata.n);
#ifdef _WIN64
  // the system unwinds through the code's frames by its function table
  if (pdata.n && RtlAddFunctionTable(base + pdataOff, pdata.n / PE_FUNCTION, (u64)(uintptr_t)base))
    funcTable = base + pdataOff;
#endif
  if (o.text.n)
    flushCode(base, o.text.n);
  if ((textSize && mprotect(base, textSize, PROT_READ | PROT_EXEC)) ||
      (roSize && mprotect(base + textSize, roSize, PROT_READ)) ||
      (auxSize && mprotect(base + iatOff, auxSize, PROT_READ)))
    fatal("cannot protect JIT code");
#endif
  if (!debug)
    return;
  SpinLock lock(jitDebugLock);
  jit_code_entry* e = new jit_code_entry{__jit_debug_descriptor.first_entry, nullptr,
                                         (const char*)symfile.p, symfile.n};
  if (e->next_entry)
    e->next_entry->prev_entry = e;
  __jit_debug_descriptor.first_entry = e;
  entry = e;
  gdbNotify(e, JIT_REGISTER_FN);
}

void JitImage::place(JitCodeCache& cache, u64 bytes, void (*write)(void* ctx, u8* to, u64 at), void* ctx) {
  if (base)
    fatal("internal: JitImage already loaded");
  {
    SpinLock hold(cache.lock);
    base = cache.reserve(bytes, &rwBase);
    cache.commit(bytes);
  }
  size = bytes;
  fromCache = true;
  L.loadVA = L.textVA = (u64)(uintptr_t)base;
#if defined(__APPLE__) && defined(__aarch64__)
  pthread_jit_write_protect_np(0);
  write(ctx, base, L.textVA);
  flushCode(base, bytes);
  pthread_jit_write_protect_np(1);
#else
  const u64 page = hostPageSize();
  u8* const from = (u8*)((uintptr_t)base & ~(uintptr_t)(page - 1));
  const size_t span = (size_t)alignUp((u64)(base + bytes - from), page);
  if (!rwBase && mprotect(from, span, PROT_READ | PROT_WRITE) != 0)
    fatal("cannot unprotect JIT code cache for emission");
  write(ctx, rwBase ? rwBase : base, L.textVA);
  if (!rwBase && mprotect(from, span, PROT_READ | PROT_EXEC) != 0)
    fatal("cannot protect JIT code cache");
  flushCode(base, bytes);
#endif
}

void JitImage::detachCache() {
  if (cacheToken) {
    if (cacheToken->refs.fetch_sub(1, std::memory_order_acq_rel) == 1)
      delete cacheToken;
    cacheToken = nullptr;
  }
  ownerCache = nullptr;
  cacheAllocSize = 0;
}

JitImage::~JitImage() {
  if (entry) {
    SpinLock lock(jitDebugLock);
    jit_code_entry* e = (jit_code_entry*)entry;
    if (e->prev_entry)
      e->prev_entry->next_entry = e->next_entry;
    else
      __jit_debug_descriptor.first_entry = e->next_entry;
    if (e->next_entry)
      e->next_entry->prev_entry = e->prev_entry;
    gdbNotify(e, JIT_UNREGISTER_FN);
    delete e;
  }
#ifdef _WIN64
  if (funcTable)
    RtlDeleteFunctionTable(funcTable);
#endif
#ifdef TLS_BLOCKS
  delete tls;
#endif
  if (dataBase)
    munmap(dataBase, dataSize);
  if (fromCache) {
    if (cacheToken) {
      if (ownerCache && cacheToken->alive.load(std::memory_order_acquire) && base && cacheAllocSize)
        ownerCache->release(base, rwBase, cacheAllocSize);
      if (cacheToken->refs.fetch_sub(1, std::memory_order_acq_rel) == 1)
        delete cacheToken;
    }
  } else if (base) {
    munmap(base - lead, size + slack);
  }
#if !defined(_WIN32) && !defined(RIVR_NO_DLOPEN)
  for (void* h : dlHandles)
    dlclose(h);
#endif
}

// ELFv1, IA-64 and PA-RISC 64 calls go through a function descriptor (entry, TOC or
// gp): rivr's ELFv2 code enters at its local entry point with r2 its TOC
// pointer (LS_GP); IA-64's rivr code needs no gp; PA64 uses 32-byte {0, 0, entry, gp}
#if (defined(__powerpc64__) && (!defined(_CALL_ELF) || _CALL_ELF == 1)) || defined(__ia64__) || (defined(__hppa__) && defined(__LP64__))
// (the barrier hides the descriptor's origin: GCC's IA-64 backend turned a
// call through it into a direct call of its address)
template <class F>
static F fnPtr(void* d) {
  __asm__ volatile("" : "+r"(d)::"memory");
  return (F)d;
}
// the local entry point's offset in st_other (ELFv2 ABI, 3.4.1)
static void* entryOf(const JitImage& img, const Obj& o, u32 idx, void* desc[4]) {
#if defined(__hppa__) && defined(__LP64__)
  desc[0] = nullptr;
  desc[1] = nullptr;
  desc[2] = img.func(o, idx);
  desc[3] = (void*)(uintptr_t)layoutAddr(o, img.L, LS_GP);
  return desc;
#else
  u32 k = o.funcs[idx].other >> 5 & 7;
  desc[0] = (u8*)img.func(o, idx) + ((1u << k) >> 2 << 2);
  desc[1] = (void*)(uintptr_t)layoutAddr(o, img.L, LS_GP);
  desc[2] = nullptr;
  desc[3] = nullptr;
  return desc;
#endif
}
#else
template <class F>
static F fnPtr(void* code) { return (F)code; }
static void* entryOf(const JitImage& img, const Obj& o, u32 idx, void* [4]) { return img.func(o, idx); }
#endif

// i386-windows: rivr's functions are stdcall
#if defined(_WIN32) && (defined(_M_IX86) || defined(__i386__))
#define JIT_CALL __stdcall
#else
#define JIT_CALL
#endif

template <class... A>
static i64 callMain(void* code, u8 retTy, bool is64, A... a) {
  if (retTy == IT_VOID) {
    fnPtr<void(JIT_CALL*)(A...)>(code)(a...);
    return 0;
  }
  if (retTy == IT_I64 && !is64)
    return fnPtr<long long(JIT_CALL*)(A...)>(code)(a...);
  return (i64)fnPtr<intptr_t(JIT_CALL*)(A...)>(code)(a...);
}

void* JitImage::lookup(const Obj& o, const char* name) const {
  if (!base || !name)
    return nullptr;
  std::string_view sv(name);
  for (u32 k = 0; k < o.funcs.n; k++)
    if (o.funcs[k].emitted && sv == S(o.funcs[k].name)) {
#if defined(__hppa__) && defined(__LP64__)
      if (k < o.fdesc.n && o.fdesc[k] >= 0)
        return (void*)(uintptr_t)(L.relroVA + (u64)o.fdesc[k]);
#endif
      return func(o, k);
    }
  return nullptr;
}

const SafepointEntry* JitImage::lookupSafepoint(const Obj& o, const void* pc) const {
  if (!base || !o.safepoints.n)
    return nullptr;
  u64 addr = (u64)(uintptr_t)pc;
  if (addr < L.textVA)
    return nullptr;
  u64 off = addr - L.textVA;
  u32 lo = 0, hi = o.safepoints.n;
  while (lo < hi) {
    u32 mid = lo + (hi - lo) / 2;
    if (o.safepoints[mid].off < off)
      lo = mid + 1;
    else
      hi = mid;
  }
  return lo < o.safepoints.n && o.safepoints[lo].off == off ? &o.safepoints[lo] : nullptr;
}

const TrapSite* JitImage::lookupTrap(const Obj& o, const void* pc) const {
  if (!base || !o.trapTable.n)
    return nullptr;
  u64 addr = (u64)(uintptr_t)pc;
  if (addr < L.textVA)
    return nullptr;
  u64 off = addr - L.textVA;
  u32 lo = 0, hi = o.trapTable.n;
  while (lo < hi) {
    u32 mid = lo + (hi - lo) / 2;
    if (o.trapTable[mid].faultOff < off)
      lo = mid + 1;
    else
      hi = mid;
  }
  return lo < o.trapTable.n && o.trapTable[lo].faultOff == off ? &o.trapTable[lo] : nullptr;
}

bool JitImage::patchGotSym(Sym sym, void* newAddr) {
  if (!extGot.n)
    return false;
  bool any = false;
  for (u32 i = 0; i < extGot.n; i++)
    if (extGot[i].first == sym) {
      if (!patchGotSlot(i, newAddr))
        return false;
      any = true;
    }
  return any;
}

bool JitImage::patchGotSlot(u32 i, void* newAddr) {
  void* slot = (void*)(uintptr_t)extGot[i].second;
#if !defined(_WIN32)
  if (!rwBase) {
    u64 page = hostPageSize();
    uintptr_t pStart = (uintptr_t)slot & ~(uintptr_t)(page - 1);
    uintptr_t pEnd = (uintptr_t)alignUp((u64)((uintptr_t)slot + sizeof(void*)), page);
    size_t pSpan = (size_t)(pEnd - pStart);
    if (mprotect((void*)pStart, pSpan, PROT_READ | PROT_WRITE) != 0)
      return false;
    memcpy(slot, &newAddr, sizeof(void*));
    mprotect((void*)pStart, pSpan, fromCache ? (PROT_READ | PROT_EXEC) : PROT_READ);
    return true;
  }
#endif
  memcpy(slot, &newAddr, sizeof(void*));
  return true;
}

// The call goes to newAddr: itself, or through its stub if that is too far away
bool JitImage::patchExtCall(const JitExtCall& call, void* newAddr) {
  const void* site = (const void*)(uintptr_t)call.second;
  if (call.slot != JitExtCall::NO_SLOT && !patchGotSlot(call.slot, newAddr))
    return false;
  if (jitPatchBranch(rwAddr(site), site, newAddr))
    return true;
  return call.slot != JitExtCall::NO_SLOT &&
         jitPatchBranch(rwAddr(site), site, (const void*)(uintptr_t)(stubVA + (u64)call.slot * stubSize));
}

bool JitImage::patchCallSym(Sym sym, void* newAddr) {
  if (!newAddr)
    return false;
  bool any = patchGotSym(sym, newAddr);
  for (const auto& e : extRel32)
    if (e.first == sym)
      any |= patchExtCall(e, newAddr);
  return any;
}

bool JitImage::patchGot(const char* name, void* newAddr) {
  if (!name || !extGot.n)
    return false;
  return patchGotSym(strtab.intern(name), newAddr);
}

bool JitImage::patchCall(const char* name, void* newAddr) {
  if (!name || !newAddr || (!extGot.n && !extRel32.n))
    return false;
  return patchCallSym(strtab.intern(name), newAddr);
}

bool jitPatchBranch(void* rwSite, const void* rxSite, const void* rxTarget) {
  if (!rwSite || !rxSite || !rxTarget)
    return false;
  struct TempRwGuard {
    uintptr_t pStart = 0;
    size_t pSpan = 0;
    bool active = false;
    ~TempRwGuard() {
#if !defined(_WIN32) && !(defined(__APPLE__) && defined(__aarch64__))
      if (active)
        mprotect((void*)pStart, pSpan, PROT_READ | PROT_EXEC);
#endif
    }
  } rwGuard;
  if (rwSite == rxSite) {
    if (void* mapped = lookupDualMapRw(rxSite)) {
      rwSite = mapped;
    } else {
#if !defined(_WIN32) && !(defined(__APPLE__) && defined(__aarch64__))
      u64 page = hostPageSize();
      rwGuard.pStart = (uintptr_t)rwSite & ~(uintptr_t)(page - 1);
      uintptr_t pEnd = (uintptr_t)alignUp((u64)((uintptr_t)rwSite + 8), page);
      rwGuard.pSpan = (size_t)(pEnd - rwGuard.pStart);
      if (mprotect((void*)rwGuard.pStart, rwGuard.pSpan, PROT_READ | PROT_WRITE) != 0)
        return false;
      rwGuard.active = true;
#endif
    }
  }
#if defined(__x86_64__) || defined(__i386__)
  u8* rw = (u8*)rwSite;
  if (rw[0] != 0xE8 && rw[0] != 0xE9)
    return false;
  i64 d = (i64)(uintptr_t)rxTarget - ((i64)(uintptr_t)rxSite + 5);
  if (d < -(1ll << 31) || d > (1ll << 31) - 1)
    return false;
  i32 rel = (i32)d;
#ifndef _MSC_VER
  if ((((uintptr_t)(rw + 1)) & 3u) == 0)
    __atomic_store_n((i32*)(rw + 1), rel, __ATOMIC_RELEASE);
  else
    memcpy(rw + 1, &rel, 4);
#else
  memcpy(rw + 1, &rel, 4);
#endif
  flushCode(rw, 5);
  if (rxSite != rwSite)
    flushCode((u8*)(uintptr_t)rxSite, 5);
  return true;
#elif defined(__aarch64__)
  u32* rw = (u32*)rwSite;
  u32 orig = *rw;
  u32 op = orig & 0xFC000000u;
  if (op != 0x14000000u && op != 0x94000000u)
    return false;
  i64 d = (i64)(uintptr_t)rxTarget - (i64)(uintptr_t)rxSite;
  if ((d & 3) != 0 || d < -(1ll << 27) || d >= (1ll << 27))
    return false;
  u32 insn = op | ((u32)(d >> 2) & 0x03FFFFFFu);
#if defined(__APPLE__)
  // MAP_JIT text: writable for this thread only while its write protection is off
  pthread_jit_write_protect_np(0);
#endif
#ifndef _MSC_VER
  __atomic_store_n(rw, insn, __ATOMIC_RELEASE);
#else
  *rw = insn;
#endif
#if defined(__APPLE__)
  pthread_jit_write_protect_np(1);
#endif
  flushCode((u8*)rw, 4);
  if (rxSite != rwSite)
    flushCode((u8*)(uintptr_t)rxSite, 4);
  return true;
#else
  (void)rwSite;
  (void)rxSite;
  (void)rxTarget;
  return false;
#endif
}

bool jitPatchRel32(void* site, void* target) { return jitPatchBranch(site, site, target); }

bool jitCompileIRToObj(IRModule& M, Target& T, const CompileOptions& opt, Obj& o, StrBuf* err) {
  struct Guard {
    Target& T;
    bool jit;
    ~Guard() {
      T.jit = jit;
      clearFatalTrap();
    }
  } guard{T, T.jit};
  T.jit = true;
  resetDiagErrors();
  jmp_buf jb;
  setFatalTrap(&jb, err);
  if (setjmp(jb) != 0)
    return false;
  compileIR(M, T, opt, o, false);
  return !M.stopped();
}

bool jitLoadObj(Obj& o, Target& T, bool debug, JitImage& img, StrBuf* err, const Vec<JitSym>* hostSyms,
                const Vec<const char*>* needed, JitCodeCache* cache) {
  struct Guard {
    Target& T;
    bool jit;
    ~Guard() {
      T.jit = jit;
      clearFatalTrap();
    }
  } guard{T, T.jit};
  T.jit = true;
  resetDiagErrors();
  jmp_buf jb;
  setFatalTrap(&jb, err);
  if (setjmp(jb) != 0)
    return false;
  img.load(o, T, debug, needed, hostSyms, cache);
  return true;
}

bool jitCompileIR(IRModule& M, Target& T, const CompileOptions& opt, JitImage& img, Obj& o, StrBuf* err,
                  const Vec<JitSym>* hostSyms, const Vec<const char*>* needed, JitCodeCache* cache,
                  const JitSymTable* symTab) {
  struct Guard {
    Target& T;
    bool jit;
    ~Guard() {
      T.jit = jit;
      clearFatalTrap();
    }
  } guard{T, T.jit};
  T.jit = true;
  resetDiagErrors();
  jmp_buf jb;
  setFatalTrap(&jb, err);
  if (setjmp(jb) != 0)
    return false;
  compileIR(M, T, opt, o, false);
  if (M.stopped())
    return false;
  img.load(o, T, opt.debug, needed, hostSyms, cache, symTab);
  return true;
}

i64 jitCallMain(const JitImage& img, const Obj& o, u32 idx, u8 retTy, bool is64, bool args, intptr_t argc, char** argv) {
  void* desc[4];
  void* code = entryOf(img, o, idx, desc);
#if defined(_MSC_VER) && defined(_M_IX86)
  // the x87 at 64-bit precision, as the start code of an executable sets it
  _controlfp(_PC_64, _MCW_PC);
#endif
  i64 r = args ? callMain(code, retTy, is64, argc, argv) : callMain(code, retTy, is64);
  fflush(stdout);
  fflush(stderr);
  return r;
}
