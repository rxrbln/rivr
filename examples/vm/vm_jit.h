// rivr - shared JIT and IR-building helpers for example VMs
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include "codegen/jit.h"
#include "codegen/target.h"
#include "comp/abi.h"
#include "comp/compile.h"
#include "comp/diag.h"
#include "comp/ir.h"
#include "vm_slab.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <unistd.h>
#ifndef _WIN32
#include <pthread.h>
#endif
#ifdef __linux__
#include <sched.h>
#endif

// Cells of a heap that fill half of the machine's memory, there is no smaller limit for programs
inline size_t vmMaxHeapCells(size_t cellSize) {
  static const size_t half = [] {
#ifdef _SC_PHYS_PAGES
    const long pages = ::sysconf(_SC_PHYS_PAGES), size = ::sysconf(_SC_PAGESIZE);
    if (pages > 0 && size > 0)
      return (size_t)std::min<u64>((u64)pages * (u64)size, SIZE_MAX) / 2;
#endif
    return (size_t)512 << 20;
  }();
  return std::max<size_t>(half / cellSize, 65536);
}

inline u32 vmAvailableCpus() {
#ifdef __linux__
  cpu_set_t cs;
  CPU_ZERO(&cs);
  if (sched_getaffinity(0, sizeof(cs), &cs) == 0) {
    int n = CPU_COUNT(&cs);
    if (n > 0)
      return (u32)n;
  }
#endif
  unsigned hc = std::thread::hardware_concurrency();
  return hc ? (u32)hc : 1u;
}

inline uintptr_t vmCurrentStackPtr() {
#if (defined(__GNUC__) || defined(__clang__)) && !defined(__rivr__)
  return (uintptr_t)__builtin_frame_address(0);
#else
  volatile char sp = 0;
  return (uintptr_t)&sp;
#endif
}

// The stack pointer itself, below all that the function keeps in its frame; 0 if that is not known here
[[gnu::always_inline]] inline uintptr_t vmFrameBottom() {
  uintptr_t sp = 0;
#if (defined(__GNUC__) || defined(__clang__)) && !defined(__rivr__)
#if defined(__x86_64__)
  __asm__ volatile("mov %%rsp, %0" : "=r"(sp));
#elif defined(__i386__)
  __asm__ volatile("movl %%esp, %0" : "=r"(sp));
#elif defined(__aarch64__)
  __asm__ volatile("mov %0, sp" : "=r"(sp));
#elif defined(__powerpc__)
  __asm__ volatile("mr %0, 1" : "=r"(sp));
#elif defined(__riscv)
  __asm__ volatile("mv %0, sp" : "=r"(sp));
#elif defined(__arm__)
  __asm__ volatile("mov %0, sp" : "=r"(sp));
#elif defined(__sparc__)
  __asm__ volatile("mov %%sp, %0" : "=r"(sp));
  if constexpr (sizeof(void*) == 8)
    sp += 2047u;  // SPARC V9 64-bit ABI stack bias
#endif
#endif
  return sp;
}

// After longjmp() the registers that belong to callers have what they had at setjmp(). A stack scan would find these old
// values for as long as nothing else comes into the registers
[[gnu::always_inline]] inline void vmClearRegisters() {
#if (defined(__GNUC__) || defined(__clang__)) && !defined(__rivr__)
#if defined(__x86_64__) && defined(_WIN32)
  __asm__ volatile("xorl %%ebx, %%ebx\n\txorl %%esi, %%esi\n\txorl %%edi, %%edi\n\txorl %%r12d, %%r12d\n\t"
                   "xorl %%r13d, %%r13d\n\txorl %%r14d, %%r14d\n\txorl %%r15d, %%r15d" ::: "rbx", "rsi", "rdi", "r12", "r13", "r14", "r15", "cc");
#elif defined(__x86_64__)
  __asm__ volatile("xorl %%ebx, %%ebx\n\txorl %%r12d, %%r12d\n\txorl %%r13d, %%r13d\n\txorl %%r14d, %%r14d\n\t"
                   "xorl %%r15d, %%r15d" ::: "rbx", "r12", "r13", "r14", "r15", "cc");
#elif defined(__aarch64__)
  __asm__ volatile("mov x19, xzr\n\tmov x20, xzr\n\tmov x21, xzr\n\tmov x22, xzr\n\tmov x23, xzr\n\t"
                   "mov x24, xzr\n\tmov x25, xzr\n\tmov x26, xzr\n\tmov x27, xzr\n\tmov x28, xzr" ::: "x19", "x20", "x21", "x22", "x23", "x24", "x25", "x26", "x27", "x28");
#elif defined(__riscv)
  __asm__ volatile("li s1, 0\n\tli s2, 0\n\tli s3, 0\n\tli s4, 0\n\tli s5, 0\n\tli s6, 0\n\t"
                   "li s7, 0\n\tli s8, 0\n\tli s9, 0\n\tli s10, 0\n\tli s11, 0" ::: "s1", "s2", "s3", "s4", "s5", "s6", "s7", "s8", "s9", "s10", "s11");
#elif defined(__arm__)
  __asm__ volatile("mov r4, #0\n\tmov r5, #0\n\tmov r6, #0\n\tmov r8, #0\n\tmov r10, #0" ::: "r4", "r5", "r6", "r8", "r10");
#elif defined(__sparc__)
  __asm__ volatile("clr %%l0\n\tclr %%l1\n\tclr %%l2\n\tclr %%l3\n\t"
                   "clr %%l4\n\tclr %%l5\n\tclr %%l6\n\tclr %%l7" ::: "l0", "l1", "l2", "l3", "l4", "l5", "l6", "l7");
#endif
#endif
}

#ifdef _WIN32
extern "C" __declspec(dllimport) void __stdcall GetCurrentThreadStackLimits(uintptr_t*, uintptr_t*);
#endif

// Where the stack of this thread has to end for scripts. What is left is for the code that they call
inline uintptr_t vmGetStackLimit(size_t reserveBytes = 512u * 1024u) {
#ifdef _WIN32
  uintptr_t low = 0, high = 0;
  GetCurrentThreadStackLimits(&low, &high);
  if (high > low)
    return low + std::min(reserveBytes, (size_t)(high - low) / 4u);
  return 0;
#elif defined(__linux__)
  static thread_local uintptr_t cachedBase = 0;
  static thread_local size_t cachedSz = 0;
  if (!cachedBase) {
    pthread_attr_t attr;
    if (pthread_getattr_np(pthread_self(), &attr) == 0) {
      void* addr = nullptr;
      size_t sz = 0;
      if (pthread_attr_getstack(&attr, &addr, &sz) == 0 && addr && sz) {
        cachedBase = (uintptr_t)addr;
        cachedSz = sz;
      }
      pthread_attr_destroy(&attr);
    }
  }
  if (cachedBase) {
#if defined(__hppa__)
    // Upward-growing stack; guard against wraparound or oversized rlimit values reported by QEMU.
    size_t effSz = cachedSz;
    if (effSz > UINTPTR_MAX - cachedBase || effSz > 64u * 1024u * 1024u)
      effSz = std::min<size_t>(8u * 1024u * 1024u, (size_t)(UINTPTR_MAX - cachedBase));
    size_t res = effSz > reserveBytes * 2u ? reserveBytes : effSz / 4u;
    uintptr_t lim = cachedBase + effSz - res;
    uintptr_t sp = vmCurrentStackPtr();
    return (sp >= cachedBase && sp < lim) ? lim : 0;
#else
    size_t res = cachedSz > reserveBytes * 2u ? reserveBytes : cachedSz / 4u;
    return cachedBase + res;
#endif
  }
#elif defined(__APPLE__)
  // macOS gives the top of the stack, which grows down; a std::thread has 512 KiB of it
  static thread_local uintptr_t cachedBase = 0;
  static thread_local size_t cachedSz = 0;
  if (!cachedBase) {
    uintptr_t top = (uintptr_t)pthread_get_stackaddr_np(pthread_self());
    size_t sz = pthread_get_stacksize_np(pthread_self());
    if (top > sz && sz > 256u * 1024u) {
      cachedBase = top - sz;
      cachedSz = sz;
    }
  }
  if (cachedBase) {
    size_t res = cachedSz > reserveBytes * 2u ? reserveBytes : cachedSz / 4u;
    return cachedBase + res;
  }
#endif
#ifndef _WIN32
  // The system does not tell: half of the usual size for threads, from where this one is at the first call
  static thread_local uintptr_t guess = 0;
  if (!guess) {
    size_t sz = 0;
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) == 0) {
      if (pthread_attr_getstacksize(&attr, &sz) != 0)
        sz = 0;
      pthread_attr_destroy(&attr);
    }
    sz = (sz ? sz : 128u * 1024u) / 2u;
#if defined(__hppa__)
    guess = vmCurrentStackPtr() + sz;
#else
    guess = vmCurrentStackPtr() - sz;
#endif
  }
  return guess;
#endif
}

// A thread of its own for fn(). Without exceptions std::thread ends the program if the system has no thread to give
class VmThread {
public:
  template <class Fn>
  static bool start(std::vector<VmThread>& to, Fn fn) {
    VmThread t;
#ifdef _WIN32
    t.thread_ = std::thread(std::move(fn));
#else
    auto job = std::make_unique<Fn>(std::move(fn));
    const auto run = [](void* p) -> void* {
      (*std::unique_ptr<Fn>(static_cast<Fn*>(p)))();
      return nullptr;
    };
    if (pthread_create(&t.thread_, nullptr, run, job.get()) != 0)
      return false;
    job.release();
#endif
    to.push_back(std::move(t));
    return true;
  }
  void join() {
#ifdef _WIN32
    thread_.join();
#else
    pthread_join(thread_, nullptr);
#endif
  }

private:
#ifdef _WIN32
  std::thread thread_;
#else
  pthread_t thread_{};
#endif
};

// Runs fn() where the compiler has room for its recursion: on this stack, or on another one if that is almost used up
template <class Fn>
bool vmWithStack(Fn&& fn) {
#if (defined(__linux__) && !defined(__hppa__)) || defined(__APPLE__)
  constexpr size_t kNeeded = 1u << 20, kOther = 8u << 20;
  const uintptr_t end = vmGetStackLimit(0);
  if (end && vmCurrentStackPtr() - end < kNeeded) {
    struct Job {
      std::remove_reference_t<Fn>& fn;
      bool ok;
    } job{fn, false};
    pthread_attr_t attr;
    pthread_t thread;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, kOther);
    auto run = [](void* p) -> void* {
      ((Job*)p)->ok = ((Job*)p)->fn();
      return nullptr;
    };
    const int failed = pthread_create(&thread, &attr, run, &job);
    pthread_attr_destroy(&attr);
    if (!failed) {
      pthread_join(thread, nullptr);
      return job.ok;
    }
  }
#endif
  return fn();
}

// End of this thread's stack, or 0 if it is not known or the stack is not in one piece that grows down
inline uintptr_t vmGetStackTop() {
#ifdef _WIN32
  uintptr_t low = 0, high = 0;
  GetCurrentThreadStackLimits(&low, &high);
  return high;
#elif defined(__linux__) && !defined(__hppa__) && !defined(__ia64__)
  static thread_local uintptr_t top = 0;
  pthread_attr_t attr;
  if (!top && pthread_getattr_np(pthread_self(), &attr) == 0) {
    void* addr = nullptr;
    size_t sz = 0;
    if (pthread_attr_getstack(&attr, &addr, &sz) == 0 && addr)
      top = (uintptr_t)addr + sz;
    pthread_attr_destroy(&attr);
  }
  return top;
#elif defined(__APPLE__)
  static thread_local uintptr_t top = 0;
  if (!top)
    top = (uintptr_t)pthread_get_stackaddr_np(pthread_self());
  return top;
#else
  return 0;
#endif
}

inline bool vmStackOverflow(uintptr_t sp, uintptr_t limit) {
  if (!limit)
    return false;
#if defined(__hppa__)
  return sp > limit;
#else
  return sp < limit;
#endif
}

inline constexpr bool kVmIs64 = (sizeof(void*) == 8);
inline constexpr u8 kVmPtrSz = static_cast<u8>(sizeof(void*));
inline constexpr u32 kVmPtrShift = kVmIs64 ? 3u : 2u;
inline constexpr IType kVmValTy = kVmIs64 ? IT_W : IT_I64;

inline constexpr u32 VM_MAX_PIC = 8;

inline size_t vmAdaptiveGcThreshold(size_t live, size_t minThresh, size_t maxThresh, size_t mul = 4,
                                    size_t prevAlloc = 0, size_t curThresh = 0, size_t infantCap = 0) {
  size_t base = std::clamp<size_t>(live * mul, minThresh, maxThresh);
  if (infantCap > base && prevAlloc >= minThresh && live * 4 < prevAlloc)
    return std::min<size_t>(infantCap, std::max<size_t>(curThresh * 2, minThresh * 2));
  return base;
}

inline double vmNowMs() {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
// Nanoseconds that this thread has run, or of the clock where the system does not tell them
inline u64 vmThreadNs() {
#ifdef CLOCK_THREAD_CPUTIME_ID
  struct timespec t;
  if (!clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t))
    return (u64)t.tv_sec * 1000000000u + (u64)t.tv_nsec;
#endif
  return (u64)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

inline u64 vmF64Bits(double d) {
  u64 u = 0;
  std::memcpy(&u, &d, sizeof(u));
  return u;
}

inline double vmBitsToF64(u64 u) {
  double d = 0.0;
  std::memcpy(&d, &u, sizeof(d));
  return d;
}

inline std::unique_ptr<Target> vmMakeHostTarget(bool allowWide = true) {
  const char* host = hostTarget();
  std::unique_ptr<Target> t(host ? targetByName(host) : nullptr);
  if (t)
    enableHostExts(*t, allowWide);
  return t;
}

inline void vmInitModule(IRModule& M, const Target& T) {
  M.wordBits = T.wordBits();
  M.ptrBits = T.ptrBits();
  M.bigEndian = T.bigEndian;
  M.cc = T.cc;
  M.softFloat = T.softFloat;
  M.abiExt = T.abiExt;
  M.features = T.features;
  M.froundModes = T.froundModes;
}

inline IRFunc* vmAddIRFunc(IRModule& M, const char* name, u8 ret, std::initializer_list<u8> params,
                           bool exported = false) {
  IRFunc* f = M.A.make<IRFunc>();
  f->name = strtab.intern(name);
  f->index = M.funcs.n;
  f->retTy = ret;
  f->retVal = ret != IT_VOID;
  f->exported = exported;
  for (u8 t : params)
    f->paramTy.push(t);
  f->nparams = f->paramTy.n;
  M.funcs.push(f);
  return f;
}

inline bool vmReadFile(const char* path, std::string& out) {
  FILE* fp = std::fopen(path, "rb");
  if (!fp)
    return false;
  char buf[4096];
  size_t n;
  while ((n = std::fread(buf, 1, sizeof(buf), fp)) > 0)
    out.append(buf, n);
  std::fclose(fp);
  return true;
}

struct VmHostDesc {
  const char* name;
  void* fn;
  u8 ret;
  u8 np;
  u8 p[6];
  bool isConst = false;
};

inline u32 vmGetHost(IRModule& M, Vec<JitSym>& syms, const VmHostDesc* descs, u32* cache, u32 id, bool nothrow = true) {
  if (cache[id] != UINT32_MAX)
    return cache[id];
  const VmHostDesc& d = descs[id];
  syms.push(JitSym{d.name, d.fn, true});
  IRFunc* f = vmAddIRFunc(M, d.name, d.ret, {}, false);
  for (u8 i = 0; i < d.np; i++)
    f->paramTy.push(d.p[i]);
  f->nparams = f->paramTy.n;
  f->nothrow = nothrow;
  f->isConst = d.isConst;
  return cache[id] = f->index;
}

inline u32 vmRegHost(IRModule& M, Vec<JitSym>& syms, const char* name, void* fn, u8 ret,
                     std::initializer_list<u8> params, bool nothrow = false) {
  syms.push(JitSym{name, fn, true});
  IRFunc* f = vmAddIRFunc(M, name, ret, params, false);
  f->nothrow = nothrow;
  return f->index;
}

inline u32 vmInternCallSig(IRModule& M, u8 retTy, const u8* paramTys, u32 nParams) {
  auto scalarArg = [&](AbiArg& a, u8 ty) {
    a.ty = ty;
    if (ty == IT_VOID)
      a.size = 0;
    else if (isFloatTy(ty))
      a.size = floatBits(ty) / 8;
    else if (ty == IT_I64)
      a.size = 8;
    else if (ty == IT_I32)
      a.size = 4;
    else
      a.size = M.wordBits / 8;
  };
  Vec<AbiArg> params;
  params.resize(nParams);
  for (u32 k = 0; k < nParams; k++)
    scalarArg(params[k], paramTys[k]);
  AbiArg ret;
  scalarArg(ret, retTy);
  AbiSig sig;
  abiSignature(M, params, ret, sig);
  CallSig cs;
  cs.locs = std::move(sig.locs);
  cs.rets = std::move(sig.rets);
  cs.locFirst = std::move(sig.locFirst);
  if (retTy != IT_VOID)
    cs.retTy.push(retTy);
  cs.argStack = sig.argStack;
  cs.pop = sig.pop;
  for (u32 i = 0; i < M.sigs.n; i++)
    if (sameCallSig(M.sigs[i], cs))
      return i;
  u32 idx = M.sigs.n;
  M.sigs.push(std::move(cs));
  return idx;
}
inline u32 vmInternCallSig(IRModule& M, u8 retTy, const std::vector<u8>& paramTys) {
  return vmInternCallSig(M, retTy, paramTys.data(), (u32)paramTys.size());
}
inline u32 vmInternCallSig(IRModule& M, u8 retTy, std::initializer_list<u8> paramTys) {
  return vmInternCallSig(M, retTy, paramTys.begin(), (u32)paramTys.size());
}

// O(1) inverted symbol -> JitImage* call-site patch index plus post-async bundle reconciliation.
struct VmPatchIndex {
  std::unordered_map<Sym, std::vector<JitImage*>> idx;

  template <class Pred>
  void index(JitImage& img, Pred&& pred) {
    auto add = [&](Sym s) {
      if (!pred(s))
        return;
      auto& vec = idx[s];
      if (vec.empty() || vec.back() != &img)
        vec.push_back(&img);
    };
    for (const auto& e : img.extGot)
      add(e.first);
    for (const auto& e : img.extRel32)
      add(e.first);
  }
  void index(JitImage& img) {
    index(img, [](Sym) { return true; });
  }
  void unindex(const JitImage& img) {
    for (auto it = idx.begin(); it != idx.end();) {
      auto& vec = it->second;
      vec.erase(std::remove(vec.begin(), vec.end(), &img), vec.end());
      it = vec.empty() ? idx.erase(it) : std::next(it);
    }
  }
  void patchSym(Sym sym, void* addr) {
    if (!addr)
      return;
    if (auto it = idx.find(sym); it != idx.end())
      for (JitImage* img : it->second)
        img->patchCallSym(sym, addr);
  }
  void patch(const char* name, void* addr) {
    if (name && addr)
      patchSym(strtab.intern(name), addr);
  }
  template <class ResolveFn>
  static void reconcile(JitImage& img, ResolveFn&& resolve) {
    auto refresh = [&](Sym s) {
      if (void* target = resolve(s))
        img.patchCallSym(s, target);
    };
    for (const auto& e : img.extGot)
      refresh(e.first);
    for (const auto& e : img.extRel32)
      refresh(e.first);
  }
};

// Register compiler-legalizer runtime helpers omitted when linking librivr-host.a without prelude.cc
// (32-bit 64-bit integer arithmetic/conversions, plus fround/fsqrt/fma fallbacks on targets without HW ops).
namespace vm_rt_detail {
inline i32 mulsi3(i32 a, i32 b) { return a * b; }
inline i32 divsi3(i32 a, i32 b) { return b ? (a == INT32_MIN && b == -1 ? INT32_MIN : a / b) : 0; }
inline u32 udivsi3(u32 a, u32 b) { return b ? a / b : 0; }
inline i32 modsi3(i32 a, i32 b) { return b ? (a == INT32_MIN && b == -1 ? 0 : a % b) : 0; }
inline u32 umodsi3(u32 a, u32 b) { return b ? a % b : 0; }
inline i64 muldi3(i64 a, i64 b) { return a * b; }
inline i64 divdi3(i64 a, i64 b) { return b ? (a == INT64_MIN && b == -1 ? INT64_MIN : a / b) : 0; }
inline u64 udivdi3(u64 a, u64 b) { return b ? a / b : 0; }
inline i64 moddi3(i64 a, i64 b) { return b ? (a == INT64_MIN && b == -1 ? 0 : a % b) : 0; }
inline u64 umoddi3(u64 a, u64 b) { return b ? a % b : 0; }
inline i64 divmoddi4(i64 a, i64 b, i64* rem) {
  if (!b) {
    if (rem)
      *rem = 0;
    return 0;
  }
  if (a == INT64_MIN && b == -1) {
    if (rem)
      *rem = 0;
    return INT64_MIN;
  }
  if (rem)
    *rem = a % b;
  return a / b;
}
inline u64 udivmoddi4(u64 a, u64 b, u64* rem) {
  if (!b) {
    if (rem)
      *rem = 0;
    return 0;
  }
  if (rem)
    *rem = a % b;
  return a / b;
}
inline double floatdidf(i64 a) { return (double)a; }
inline double floatundidf(u64 a) { return (double)a; }
inline float floatdisf(i64 a) { return (float)a; }
inline float floatundisf(u64 a) { return (float)a; }
inline i64 fixdfdi(double a) { return (i64)a; }
inline u64 fixunsdfdi(double a) { return (u64)a; }
inline i64 fixsfdi(float a) { return (i64)a; }
inline u64 fixunssfdi(float a) { return (u64)a; }
inline double rvTrunc(double x) { return std::trunc(x); }
inline double rvFloor(double x) { return std::floor(x); }
inline double rvCeil(double x) { return std::ceil(x); }
inline double rvRound(double x) { return std::round(x); }
inline double rvRint(double x) { return std::rint(x); }
inline float rvTruncf(float x) { return std::truncf(x); }
inline float rvFloorf(float x) { return std::floorf(x); }
inline float rvCeilf(float x) { return std::ceilf(x); }
inline float rvRoundf(float x) { return std::roundf(x); }
inline float rvRintf(float x) { return std::rintf(x); }
inline double rvSqrt(double x) { return std::sqrt(x); }
inline float rvSqrtf(float x) { return std::sqrtf(x); }
inline double rvFma(double x, double y, double z) { return std::fma(x, y, z); }
inline float rvFmaf(float x, float y, float z) { return std::fmaf(x, y, z); }
}  // namespace vm_rt_detail

inline void vmRegLegalizeHelpers(IRModule& M, Vec<JitSym>& syms, const Target& T) {
  auto regC = [&](const char* name, void* fn, u8 ret, std::initializer_list<u8> params) {
    u32 idx = vmRegHost(M, syms, name, fn, ret, params, true);
    M.funcs[idx]->isConst = true;
  };
  if (T.wordBits() < 64) {
    if (!(T.features & FT_MUL))
      regC("__mulsi3", (void*)vm_rt_detail::mulsi3, IT_W, {IT_W, IT_W});
    if (!(T.features & FT_DIV)) {
      regC("__divsi3", (void*)vm_rt_detail::divsi3, IT_W, {IT_W, IT_W});
      regC("__udivsi3", (void*)vm_rt_detail::udivsi3, IT_W, {IT_W, IT_W});
      regC("__modsi3", (void*)vm_rt_detail::modsi3, IT_W, {IT_W, IT_W});
      regC("__umodsi3", (void*)vm_rt_detail::umodsi3, IT_W, {IT_W, IT_W});
    }
    regC("__muldi3", (void*)vm_rt_detail::muldi3, IT_I64, {IT_I64, IT_I64});
    regC("__divdi3", (void*)vm_rt_detail::divdi3, IT_I64, {IT_I64, IT_I64});
    regC("__udivdi3", (void*)vm_rt_detail::udivdi3, IT_I64, {IT_I64, IT_I64});
    regC("__moddi3", (void*)vm_rt_detail::moddi3, IT_I64, {IT_I64, IT_I64});
    regC("__umoddi3", (void*)vm_rt_detail::umoddi3, IT_I64, {IT_I64, IT_I64});
    vmRegHost(M, syms, "__divmoddi4", (void*)vm_rt_detail::divmoddi4, IT_I64, {IT_I64, IT_I64, IT_W}, true);
    vmRegHost(M, syms, "__udivmoddi4", (void*)vm_rt_detail::udivmoddi4, IT_I64, {IT_I64, IT_I64, IT_W}, true);
    regC("__floatdidf", (void*)vm_rt_detail::floatdidf, IT_F64, {IT_I64});
    regC("__floatundidf", (void*)vm_rt_detail::floatundidf, IT_F64, {IT_I64});
    regC("__floatdisf", (void*)vm_rt_detail::floatdisf, IT_F32, {IT_I64});
    regC("__floatundisf", (void*)vm_rt_detail::floatundisf, IT_F32, {IT_I64});
    regC("__fixdfdi", (void*)vm_rt_detail::fixdfdi, IT_I64, {IT_F64});
    regC("__fixunsdfdi", (void*)vm_rt_detail::fixunsdfdi, IT_I64, {IT_F64});
    regC("__fixsfdi", (void*)vm_rt_detail::fixsfdi, IT_I64, {IT_F32});
    regC("__fixunssfdi", (void*)vm_rt_detail::fixunssfdi, IT_I64, {IT_F32});
  } else {
    if (!(T.features & FT_MUL))
      regC("__muldi3", (void*)vm_rt_detail::muldi3, IT_I64, {IT_I64, IT_I64});
    if (!(T.features & FT_DIV)) {
      regC("__divdi3", (void*)vm_rt_detail::divdi3, IT_I64, {IT_I64, IT_I64});
      regC("__udivdi3", (void*)vm_rt_detail::udivdi3, IT_I64, {IT_I64, IT_I64});
      regC("__moddi3", (void*)vm_rt_detail::moddi3, IT_I64, {IT_I64, IT_I64});
      regC("__umoddi3", (void*)vm_rt_detail::umoddi3, IT_I64, {IT_I64, IT_I64});
    }
  }
  if (!(T.features & FT_FROUND) || (T.froundModes & 0x17u) != 0x17u) {
    regC("__rv_trunc", (void*)vm_rt_detail::rvTrunc, IT_F64, {IT_F64});
    regC("__rv_floor", (void*)vm_rt_detail::rvFloor, IT_F64, {IT_F64});
    regC("__rv_ceil", (void*)vm_rt_detail::rvCeil, IT_F64, {IT_F64});
    regC("__rv_round", (void*)vm_rt_detail::rvRound, IT_F64, {IT_F64});
    regC("__rv_rint", (void*)vm_rt_detail::rvRint, IT_F64, {IT_F64});
    regC("__rv_truncf", (void*)vm_rt_detail::rvTruncf, IT_F32, {IT_F32});
    regC("__rv_floorf", (void*)vm_rt_detail::rvFloorf, IT_F32, {IT_F32});
    regC("__rv_ceilf", (void*)vm_rt_detail::rvCeilf, IT_F32, {IT_F32});
    regC("__rv_roundf", (void*)vm_rt_detail::rvRoundf, IT_F32, {IT_F32});
    regC("__rv_rintf", (void*)vm_rt_detail::rvRintf, IT_F32, {IT_F32});
  }
  if (!(T.features & FT_FSQRT)) {
    regC("__rv_sqrt", (void*)vm_rt_detail::rvSqrt, IT_F64, {IT_F64});
    regC("__rv_sqrtf", (void*)vm_rt_detail::rvSqrtf, IT_F32, {IT_F32});
  }
  if (!(T.features & FT_FMA)) {
    regC("__rv_fma", (void*)vm_rt_detail::rvFma, IT_F64, {IT_F64, IT_F64, IT_F64});
    regC("__rv_fmaf", (void*)vm_rt_detail::rvFmaf, IT_F32, {IT_F32, IT_F32, IT_F32});
  }
}

inline constexpr u32 VM_PROB_LIKELY = 1000;  // 99.9% tgt[0] (hot fast path)
inline constexpr u32 VM_PROB_UNLIKELY = 2;   //  0.1% tgt[0] (cold slow path)
inline constexpr u32 VM_PROB_LOOP = 951;     // 95.0% back-edge taken

inline Inst* vmEmitCondBrProb(IRFunc* f, Block* from, Inst* cond, Block* t, Block* e, u32 prob = 0,
                              const Loc& loc = IRFunc::zeroLoc) {
  Inst* br = irEmitCondBr(f, from, cond, t, e, loc);
  if (prob)
    br->aux = prob;
  return br;
}

struct VmIRBuilder {
  IRFunc* f;

  Inst* cW(Block* b, i64 v) const { return f->emitConstEnd(b, v, IT_W); }
  Inst* cVal(Block* b, i64 v) const { return f->emitConstEnd(b, v, kVmValTy); }
  Inst* cF(Block* b, double d) const { return f->emitConstEnd(b, (i64)vmF64Bits(d), IT_F64); }
  Inst* cF32(Block* b, float v) const {
    u32 u = 0;
    std::memcpy(&u, &v, sizeof(u));
    return f->emitConstEnd(b, (i64)u, IT_F32);
  }
  Inst* arg(Block* b, u32 i, u8 ty = IT_W) const {
    Inst* a = f->emitEnd(b, Op::Arg, ty);
    a->imm = i;
    return a;
  }
  Inst* slot(Block* b, u32 bytes = 8, u32 align = 8) const {
    u32 idx = f->slots.n;
    f->slots.push(Slot{bytes, align});
    Inst* s = f->emitEnd(b, Op::Slot, IT_W);
    s->imm = idx;
    return s;
  }
  Inst* ld(Block* b, Inst* p, u8 ty = IT_W, u8 tc = TC_ANY, u8 sz = 8, bool sgn = false) const {
    Inst* i = f->emitEnd(b, Op::Load, ty, IRFunc::zeroLoc, p);
    i->size = sz;
    i->sign = sgn;
    i->tc = tc;
    return i;
  }
  void st(Block* b, Inst* p, Inst* v, u8 tc = TC_ANY, u8 sz = 8) const {
    Inst* i = f->emitEnd(b, Op::Store, IT_VOID, IRFunc::zeroLoc, p, v);
    i->size = sz;
    i->tc = tc;
  }
  Inst* ldOff(Block* b, Inst* base, i64 off, u8 ty = IT_W, u8 tc = TC_ANY, u8 sz = 8, bool sgn = false) const {
    Inst* p = off ? bin(b, Op::Add, IT_W, base, cW(b, off)) : base;
    return ld(b, p, ty, tc, sz, sgn);
  }
  void stOff(Block* b, Inst* base, i64 off, Inst* v, u8 tc = TC_ANY, u8 sz = 8) const {
    Inst* p = off ? bin(b, Op::Add, IT_W, base, cW(b, off)) : base;
    st(b, p, v, tc, sz);
  }
  Inst* elemPtr(Block* b, Inst* base, Inst* idx, u32 sh = 3) const {
    Inst* off = sh ? bin(b, Op::Shl, IT_W, idx, cW(b, sh)) : idx;
    return bin(b, Op::Add, IT_W, base, off);
  }
  Inst* ext(Block* b, Op op, Inst* x, u32 bits = 32) const {
    Inst* r = f->emitEnd(b, op, IT_W, IRFunc::zeroLoc, x);
    r->imm = bits;
    return r;
  }
  Inst* fToI(Block* b, Inst* x, bool sgn = true, u8 ty = IT_W) const {
    Inst* r = f->emitEnd(b, Op::FToI, ty, IRFunc::zeroLoc, x);
    r->sign = sgn;
    return r;
  }
  Inst* iToF(Block* b, Inst* x, bool sgn = true, u8 ty = IT_F64) const {
    Inst* r = f->emitEnd(b, Op::IToF, ty, IRFunc::zeroLoc, x);
    r->sign = sgn;
    return r;
  }
  Inst* un(Block* b, Op op, u8 ty, Inst* a) const { return f->emitEnd(b, op, ty, IRFunc::zeroLoc, a); }
  Inst* bin(Block* b, Op op, u8 ty, Inst* a, Inst* y) const { return f->emitEnd(b, op, ty, IRFunc::zeroLoc, a, y); }
  Inst* binC(Block* b, Op op, Inst* a, i64 imm) const { return bin(b, op, IT_W, a, cW(b, imm)); }
  Inst* flagMaskZero(Block* b, Inst* fl, i64 mask) const { return binC(b, Op::Eq, binC(b, Op::And, fl, mask), 0); }
  Inst* cmp(Block* b, Op op, Inst* a, Inst* y) const { return f->emitEnd(b, op, IT_W, IRFunc::zeroLoc, a, y); }
  Inst* sel(Block* b, Inst* c, Inst* t, Inst* e, u8 ty = IT_W) const {
    return f->emitEnd(b, Op::Select, ty, IRFunc::zeroLoc, c, t, e);
  }
  Inst* ldPtr(Block* b, Inst* p, u8 tc = TC_ANY) const { return ld(b, p, IT_W, tc, kVmPtrSz, false); }
  void stPtr(Block* b, Inst* p, Inst* v, u8 tc = TC_ANY) const { st(b, p, v, tc, kVmPtrSz); }
  Inst* ldOffPtr(Block* b, Inst* base, i64 off, u8 tc = TC_ANY) const {
    return ldOff(b, base, off, IT_W, tc, kVmPtrSz, false);
  }
  void stOffPtr(Block* b, Inst* base, i64 off, Inst* v, u8 tc = TC_ANY) const {
    stOff(b, base, off, v, tc, kVmPtrSz);
  }
  Inst* ldVal(Block* b, Inst* p, u8 tc = TC_ANY) const { return ld(b, p, kVmValTy, tc, 8, false); }
  void stVal(Block* b, Inst* p, Inst* v, u8 tc = TC_ANY) const { st(b, p, v, tc, 8); }
  Inst* ldOffVal(Block* b, Inst* base, i64 off, u8 tc = TC_ANY) const {
    return ldOff(b, base, off, kVmValTy, tc, 8, false);
  }
  void stOffVal(Block* b, Inst* base, i64 off, Inst* v, u8 tc = TC_ANY) const { stOff(b, base, off, v, tc, 8); }
  Inst* truncW(Block* b, Inst* x) const {
    if constexpr (kVmIs64)
      return x;
    return x->ty == IT_W ? x : f->emitEnd(b, Op::Trunc64, IT_W, IRFunc::zeroLoc, x);
  }
  Inst* zext64(Block* b, Inst* x) const {
    if constexpr (kVmIs64)
      return x;
    if (x->ty == kVmValTy)
      return x;
    Inst* r = f->emitEnd(b, Op::Ext64, kVmValTy, IRFunc::zeroLoc, x);
    r->sign = false;
    return r;
  }
  Inst* sext64(Block* b, Inst* x) const {
    if constexpr (kVmIs64)
      return x;
    if (x->ty == kVmValTy)
      return x;
    Inst* r = f->emitEnd(b, Op::Ext64, kVmValTy, IRFunc::zeroLoc, x);
    r->sign = true;
    return r;
  }
  Inst* bitcastW(Block* b, Inst* v) const { return un(b, Op::Bitcast, IT_W, v); }
  Inst* bitcastVal(Block* b, Inst* v) const { return un(b, Op::Bitcast, kVmValTy, v); }
  Inst* bitcastF(Block* b, Inst* v) const { return un(b, Op::Bitcast, IT_F64, v); }
  Inst* phi2(Block* b, u8 ty, Inst* a, Inst* y) const {
    Inst* p = f->emitEnd(b, Op::Phi, ty);
    addArg(p, a);
    addArg(p, y);
    return p;
  }
  Inst* phi3(Block* b, u8 ty, Inst* a, Inst* y, Inst* z) const {
    Inst* p = f->emitEnd(b, Op::Phi, ty);
    addArg(p, a);
    addArg(p, y);
    addArg(p, z);
    return p;
  }
  Inst* phiN(Block* b, const std::vector<Inst*>& vals, u8 ty = IT_W) const {
    Inst* p = f->emitEnd(b, Op::Phi, ty);
    for (Inst* v : vals)
      addArg(p, v);
    return p;
  }
  Inst* call(Block* b, u32 idx, u8 retTy, std::initializer_list<Inst*> args) const {
    Inst* c = f->emitEnd(b, Op::Call, retTy);
    c->imm = idx;
    for (Inst* a : args)
      addArg(c, a);
    return c;
  }
  Inst* callVec(Block* b, u32 idx, u8 retTy, const std::vector<Inst*>& args) const {
    Inst* c = f->emitEnd(b, Op::Call, retTy);
    c->imm = idx;
    for (Inst* a : args)
      addArg(c, a);
    return c;
  }
  Inst* br(Block* from, Block* to) const { return irEmitBr(f, from, to, IRFunc::zeroLoc); }
  Inst* condBr(Block* from, Inst* c, Block* t, Block* e, u32 prob = 0) const {
    return vmEmitCondBrProb(f, from, c, t, e, prob);
  }
  Inst* ret(Block* b, Inst* v = nullptr) const {
    return v ? f->emitEnd(b, Op::Ret, IT_VOID, IRFunc::zeroLoc, v) : f->emitEnd(b, Op::Ret, IT_VOID, IRFunc::zeroLoc);
  }
  Inst* safepoint(Block* b, u32 id, std::initializer_list<Inst*> args) const {
    Inst* s = f->emitEnd(b, Op::Safepoint, IT_VOID);
    s->imm = (i64)id;
    for (Inst* a : args)
      addArg(s, a);
    return s;
  }
  template <class Pool>
  void emitSlabWriteBarrier(Block* b, Inst* ptr, u8 cardTc) const {
    static_assert(sizeof(Pool::ChunkHdr::cardBytes) == Pool::NUM_CARDS,
                  "emitSlabWriteBarrier requires a generational slab pool with cardBytes");
    Inst* hdr = binC(b, Op::And, ptr, ~(i64)(Pool::ALIGN - 1u));
    Inst* idx = binC(b, Op::And, binC(b, Op::ShrL, ptr, (i64)Pool::CARD_SHIFT), (i64)(Pool::NUM_CARDS - 1u));
    st(b, bin(b, Op::Add, IT_W, hdr, idx), cW(b, 1), cardTc, 1);
  }
  [[gnu::noinline]] Inst* emitShortStrProbeKey(Block* b, Inst* key, const void* entriesBase, u32 bits, u32 valOff,
                                               u8 tc, Block* hitB, Block* missB, u32 hitProb = VM_PROB_LIKELY) const {
    Inst* mul = bin(b, Op::Mul, kVmValTy, key, cVal(b, (i64)0x9e3779b97f4a7c15ULL));
    Inst* ci = truncW(b, bin(b, Op::ShrL, kVmValTy, mul, cW(b, (i64)(64u - bits))));
    Inst* ep = elemPtr(b, cW(b, (i64)(uintptr_t)entriesBase), ci, 4);
    condBr(b, cmp(b, Op::Eq, ldVal(b, ep, tc), key), hitB, missB, hitProb);
    return ldOffPtr(hitB, ep, (i64)valOff, tc);
  }
  [[gnu::noinline]] Inst* emitShortStrProbe(Block* b, Inst* ptr, Inst* sl, const void* entriesBase, u32 bits,
                                            u32 valOff, u8 tc, Block* hitB, Block* missB, u32 hitProb = VM_PROB_LIKELY,
                                            bool bigEndian =
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
                                                true
#else
                                                false
#endif
  ) const {
    Inst* raw = ldVal(b, ptr, TC_RO);
    raw->aux = 1;
    Inst* sh = bin(b, Op::Sub, IT_W, cW(b, 64), binC(b, Op::Shl, sl, 3));
    Inst* bytes = bigEndian
                      ? bin(b, Op::ShrL, kVmValTy, raw, sh)
                      : bin(b, Op::And, kVmValTy, raw, bin(b, Op::ShrL, kVmValTy, cVal(b, -1), sh));
    Inst* key = bin(b, Op::Or, kVmValTy, bytes, bin(b, Op::Shl, kVmValTy, zext64(b, sl), cW(b, 56)));
    return emitShortStrProbeKey(b, key, entriesBase, bits, valOff, tc, hitB, missB, hitProb);
  }
  [[gnu::noinline]] Inst* emitFmodF64(Block*& cur, Inst* af, Inst* bf, u32 fmodFuncIdx) const {
    auto fastSlowF64 = [&](Inst* cond, auto&& mkFast, auto&& mkSlow, u32 prob) -> Inst* {
      Block *bFast = f->newBlock(nullptr), *bSlow = f->newBlock(nullptr), *bJoin = f->newBlock(nullptr);
      condBr(cur, cond, bFast, bSlow, prob);
      Inst* vf = mkFast(bFast);
      br(bFast, bJoin);
      Inst* vs = mkSlow(bSlow);
      br(bSlow, bJoin);
      cur = bJoin;
      return phi2(bJoin, IT_F64, vf, vs);
    };
    i64 constDiv = 0;
    if (bf->op == Op::Const) {
      double bd = 0.0;
      std::memcpy(&bd, &bf->imm, 8);
      if (bd >= 1.0 && bd <= 2147483647.0 && bd == std::floor(bd))
        constDiv = (i64)bd;
    } else if (bf->op == Op::IToF && bf->args.n == 1 && bf->args[0]->op == Op::Const) {
      i64 bv = bf->args[0]->imm;
      if (bv >= 1 && bv <= 2147483647)
        constDiv = bv;
    }
    if (constDiv > 0 && (constDiv & (constDiv - 1)) == 0) {
      Inst* aBits = bitcastVal(cur, af);
      Inst* absBits = bin(cur, Op::And, kVmValTy, aBits, cVal(cur, (i64)0x7fffffffffffffffULL));
      Inst* isFin = cmp(cur, Op::LtU, absBits, cVal(cur, (i64)0x7ff0000000000000ULL));
      double bd = (double)constDiv;
      return fastSlowF64(
          isFin,
          [&](Block*& bl) {
            Inst* q = un(bl, Op::FRound, IT_F64, bin(bl, Op::FMul, IT_F64, af, cF(bl, 1.0 / bd)));
            q->imm = FR_TRUNC;
            Inst* rem = bin(bl, Op::FSub, IT_F64, af, bin(bl, Op::FMul, IT_F64, q, cF(bl, bd)));
            Inst* sign = bin(bl, Op::And, kVmValTy, aBits, cVal(bl, (i64)0x8000000000000000ULL));
            return bitcastF(bl, bin(bl, Op::Or, kVmValTy, bitcastVal(bl, rem), sign));
          },
          [&](Block*& bl) { return call(bl, fmodFuncIdx, IT_F64, {af, bf}); }, 999);
    }
    Inst* ai = fToI(cur, af, true, IT_W);
    i64 maxBits = kVmIs64 ? (i64)0x4330000000000000ULL : (i64)0x41e0000000000000ULL;
    Inst* aOk = bin(cur, Op::And, IT_W, cmp(cur, Op::LtU, bitcastVal(cur, af), cVal(cur, maxBits)),
                    cmp(cur, Op::FEq, iToF(cur, ai), af));
    Inst* ok = aOk;
    Inst* bi = nullptr;
    if (!constDiv) {
      bi = fToI(cur, bf, true, IT_W);
      ok = bin(cur, Op::And, IT_W, aOk,
               bin(cur, Op::And, IT_W,
                   bin(cur, Op::And, IT_W, cmp(cur, Op::LeS, cW(cur, 1), bi), cmp(cur, Op::LeS, bi, cW(cur, 2147483647))),
                   cmp(cur, Op::FEq, iToF(cur, bi), bf)));
    }
    return fastSlowF64(
        ok,
        [&](Block*& bl) {
          Inst* div = constDiv ? cW(bl, constDiv) : bi;
          Inst* r = bin(bl, Op::RemS, IT_W, ai, div);
          r->noOvf = true;
          return iToF(bl, r);
        },
        [&](Block*& bl) { return call(bl, fmodFuncIdx, IT_F64, {af, bf}); }, 999);
  }
  [[gnu::noinline]] Inst* emitFastPowF64(Block*& cur, Inst* a0, Inst* a1, u32 powFuncIdx) const {
    auto fastSlowF64 = [&](Inst* cond, auto&& mkFast, auto&& mkSlow, u32 prob) -> Inst* {
      Block *bFast = f->newBlock(nullptr), *bSlow = f->newBlock(nullptr), *bJoin = f->newBlock(nullptr);
      condBr(cur, cond, bFast, bSlow, prob);
      Inst* vf = mkFast(bFast);
      br(bFast, bJoin);
      Inst* vs = mkSlow(bSlow);
      br(bSlow, bJoin);
      cur = bJoin;
      return phi2(bJoin, IT_F64, vf, vs);
    };
    if (a1 && a1->op == Op::Const) {
      double ev = 0.0;
      std::memcpy(&ev, &a1->imm, 8);
      if (ev == 2.0)
        return bin(cur, Op::FMul, IT_F64, a0, a0);
      if (ev == 0.5)
        return fastSlowF64(
            cmp(cur, Op::FLt, cF(cur, 0.0), a0),
            [&](Block*& bf) { return un(bf, Op::FSqrt, IT_F64, a0); },
            [&](Block*& bs) { return call(bs, powFuncIdx, IT_F64, {a0, a1}); }, 950);
    }
    if (a0 && a0->op == Op::Const)
      return call(cur, powFuncIdx, IT_F64, {a0, a1});
    Inst* isPosZero = cmp(cur, Op::Eq, bitcastVal(cur, a0), cVal(cur, 0));
    Inst* expPos = cmp(cur, Op::FLt, cF(cur, 0.0), a1);
    return fastSlowF64(
        bin(cur, Op::And, IT_W, isPosZero, expPos),
        [&](Block*& bf) { return cF(bf, 0.0); },
        [&](Block*& bs) { return call(bs, powFuncIdx, IT_F64, {a0, a1}); }, 500);
  }
  [[gnu::noinline]] Inst* emitFastBumpAlloc(Block*& b, Block* slowB, void* bumpP, void* endP, void* flP, size_t elemSz,
                                            size_t nextOff, u8 bumpTc, u8 nextTc) const {
    Inst* bumpAddr = cW(b, (i64)(uintptr_t)bumpP);
    Inst* ptr = ldPtr(b, bumpAddr, bumpTc);
    Inst* end = ldPtr(b, cW(b, (i64)(uintptr_t)endP), bumpTc);
    Block *bBump = f->newBlock(nullptr), *bTryFree = f->newBlock(nullptr), *bFree = f->newBlock(nullptr),
          *bOk = f->newBlock(nullptr);
    condBr(b, bin(b, Op::LtU, IT_W, ptr, end), bBump, bTryFree, VM_PROB_LIKELY);
    stPtr(bBump, bumpAddr, bin(bBump, Op::Add, IT_W, ptr, cW(bBump, (i64)elemSz)), bumpTc);
    br(bBump, bOk);
    Inst* flAddr = cW(bTryFree, (i64)(uintptr_t)flP);
    Inst* fPtr = ldPtr(bTryFree, flAddr, bumpTc);
    condBr(bTryFree, bin(bTryFree, Op::Ne, IT_W, fPtr, cW(bTryFree, 0)), bFree, slowB, VM_PROB_LIKELY);
    Inst* nxt = ldOffPtr(bFree, fPtr, (i64)nextOff, nextTc);
    stPtr(bFree, flAddr, nxt, bumpTc);
    br(bFree, bOk);
    b = bOk;
    return phi2(bOk, IT_W, ptr, fPtr);
  }
  [[gnu::noinline]] Inst* emitGcFrameLink(Block* b, void* topAddr, Inst* frameSlot, Inst* slotsPtr, i64 count,
                                          u8 topTc, u8 frameTc) const {
    Inst* topA = cW(b, (i64)(uintptr_t)topAddr);
    Inst* prev = ldPtr(b, topA, topTc);
    stOffPtr(b, frameSlot, (i64)offsetof(VmGcFrame, prev), prev, frameTc);
    stOffPtr(b, frameSlot, (i64)offsetof(VmGcFrame, slots), slotsPtr, frameTc);
    stOffVal(b, frameSlot, (i64)offsetof(VmGcFrame, count), cVal(b, count), frameTc);
    stPtr(b, topA, frameSlot, topTc);
    return prev;
  }
  void emitGcFrameUnlink(Block* b, void* topAddr, Inst* prev, u8 topTc) const {
    stPtr(b, cW(b, (i64)(uintptr_t)topAddr), prev, topTc);
  }
  [[gnu::noinline]] void emitStackCheck(Block*& b, Inst* spAddr, uintptr_t limit, u32 throwIdx,
                                        std::initializer_list<Inst*> args, u8 throwRetTy = kVmValTy) const {
    Block *bOk = f->newBlock(nullptr), *bErr = f->newBlock(nullptr);
#if defined(__hppa__)
    condBr(b, bin(b, Op::LtU, IT_W, cW(b, (i64)limit), spAddr), bErr, bOk, VM_PROB_UNLIKELY);
#else
    condBr(b, bin(b, Op::LtU, IT_W, spAddr, cW(b, (i64)limit)), bErr, bOk, VM_PROB_UNLIKELY);
#endif
    call(bErr, throwIdx, throwRetTy, args);
    f->emitEnd(bErr, Op::Ret, IT_VOID, IRFunc::zeroLoc)->imm = RET_NEVER;
    b = bOk;
  }
};

// Generic 1-or-2-level self-recursion peeling for small tree-recursive JIT functions (e.g. binarytrees, fib).
// When numTagBound != 0, folds NaN-boxing numeric checks (< numTagBound / <= numTagBound-1) on known f64 args.
[[gnu::noinline, gnu::cold]] inline void vmPeelSelfCalls(IRFunc* f, int maxLevels = 1, u64 numTagBound = 0) {
  struct OrigInst {
    Inst* i;
    Op op;
    u8 ty, size, tc;
    bool sign, vol, ptr;
    i64 imm;
    u32 aux;
    Loc loc;
    Block* tgt[2];
    std::vector<Inst*> args;
  };
  std::vector<Block*> origBlocks;
  std::vector<std::vector<OrigInst>> origInsts;
  std::vector<std::vector<Block*>> origPreds;
  std::vector<Inst*> selfCalls;
  origBlocks.reserve(f->blocks.n);
  origInsts.reserve(f->blocks.n);
  origPreds.reserve(f->blocks.n);
  for (u32 bi = 0; bi < f->blocks.n; bi++) {
    Block* b = f->blocks[bi];
    origBlocks.push_back(b);
    std::vector<OrigInst> ins;
    ins.reserve(b->insts.n);
    for (u32 ii = 0; ii < b->insts.n; ii++) {
      Inst* i = b->insts[ii];
      if (i->dead)
        continue;
      if (i->op == Op::Switch || i->op == Op::JumpTable || i->op == Op::CountBr)
        return;
      OrigInst oi{i, i->op, i->ty, i->size, i->tc, i->sign, i->vol, i->ptr, i->imm, i->aux, i->loc, {nullptr, nullptr}, {}};
      if (hasTgt(i->op)) {
        oi.tgt[0] = i->tgt[0];
        oi.tgt[1] = i->tgt[1];
      }
      oi.args.reserve(i->args.n);
      for (u32 ai = 0; ai < i->args.n; ai++)
        oi.args.push_back(i->args[ai]);
      ins.push_back(std::move(oi));
      if (i->op == Op::Call && (u32)i->imm == f->index)
        selfCalls.push_back(i);
    }
    origInsts.push_back(std::move(ins));
    std::vector<Block*> ps;
    for (u32 pi = 0; pi < b->preds.n; pi++)
      ps.push_back(b->preds[pi]);
    origPreds.push_back(std::move(ps));
  }
  if (selfCalls.size() < 2 || selfCalls.size() > 4 || origBlocks.size() > 36)
    return;
  std::unordered_map<Block*, u32> bIdx;
  for (u32 bi = 0; bi < origBlocks.size(); bi++)
    bIdx[origBlocks[bi]] = bi;
  u32 origSlots = f->slots.n;
  std::vector<Slot> slotSnap;
  slotSnap.reserve(origSlots);
  for (u32 si = 0; si < origSlots; si++)
    slotSnap.push_back(f->slots[si]);

  std::vector<Inst*> workCalls = std::move(selfCalls);
  for (int lv = 0; lv < maxLevels && !workCalls.empty(); lv++) {
    if (lv > 0 && f->blocks.n + workCalls.size() * origBlocks.size() > 160)
      break;
    std::vector<Inst*> nextCalls;
    for (Inst* c : workCalls) {
      Block* cb = c->bb;
      u32 pos = 0;
      while (pos < cb->insts.n && cb->insts[pos] != c)
        pos++;
      if (pos >= cb->insts.n)
        continue;
      Block* after = f->newBlock(nullptr);
      Inst* callSp = nullptr;
      for (u32 k = pos + 1; k < cb->insts.n; k++) {
        Inst* mv = cb->insts[k];
        if (!callSp && k == pos + 1 && mv->op == Op::Safepoint) {
          callSp = mv;
          continue;
        }
        mv->bb = after;
        after->insts.push(mv);
      }
      cb->insts.n = pos;
      for (u32 si = 0; si < cb->succs.n; si++) {
        Block* s = cb->succs[si];
        after->succs.push(s);
        for (u32 pi = 0; pi < s->preds.n; pi++)
          if (s->preds[pi] == cb)
            s->preds[pi] = after;
      }
      cb->succs.clear();

      u32 slotBase = f->slots.n;
      for (const Slot& sl : slotSnap)
        f->slots.push(sl);

      std::vector<Block*> clB(origBlocks.size());
      for (size_t bi = 0; bi < origBlocks.size(); bi++)
        clB[bi] = f->newBlock(nullptr);
      std::unordered_map<Inst*, Inst*> iMap;
      std::unordered_set<Inst*> knownNumArgs;
      auto isPureF64Producer = [](Inst* v) -> bool {
        if (!v || v->ty != IT_F64)
          return false;
        switch (v->op) {
        case Op::FAdd:
        case Op::FSub:
        case Op::FMul:
        case Op::FDiv:
        case Op::FNeg:
        case Op::FSqrt:
        case Op::FAbs:
        case Op::FRound:
        case Op::FMin:
        case Op::FMax:
        case Op::IToF:
        case Op::Const:
          return true;
        default:
          return false;
        }
      };
      std::unordered_map<Inst*, i64> origConstW;
      if (numTagBound)
        for (size_t bi = 0; bi < origBlocks.size(); bi++)
          for (const OrigInst& oi : origInsts[bi])
            if (oi.op == Op::Const && oi.ty == kVmValTy)
              origConstW[oi.i] = oi.imm;
      for (size_t bi = 0; bi < origBlocks.size(); bi++) {
        for (const OrigInst& oi : origInsts[bi]) {
          if (oi.op == Op::Arg) {
            Inst* av = c->args[(u32)oi.imm];
            iMap[oi.i] = av;
            if (numTagBound && av->op == Op::Bitcast && av->ty == kVmValTy && av->args.n == 1 && isPureF64Producer(av->args[0]))
              knownNumArgs.insert(oi.i);
            continue;
          }
          if (oi.op == Op::Ret || oi.op == Op::Br || oi.op == Op::CondBr)
            continue;
          if (!knownNumArgs.empty() && oi.args.size() == 2 && knownNumArgs.count(oi.args[0])) {
            auto cit = origConstW.find(oi.args[1]);
            if (cit != origConstW.end() &&
                ((oi.op == Op::LtU && (u64)cit->second == numTagBound) ||
                 (oi.op == Op::LeU && (u64)cit->second == numTagBound - 1ull))) {
              iMap[oi.i] = f->emitConstEnd(clB[bi], 1, IT_W);
              continue;
            }
          }
          Inst* ni = f->emitEnd(clB[bi], oi.op, oi.ty, oi.loc);
          ni->size = oi.size;
          ni->sign = oi.sign;
          ni->vol = oi.vol;
          ni->ptr = oi.ptr;
          ni->tc = oi.tc;
          ni->imm = (oi.op == Op::Slot) ? (oi.imm + (i64)slotBase) : oi.imm;
          ni->aux = oi.aux;
          iMap[oi.i] = ni;
          if (oi.op == Op::Call && (u32)oi.imm == f->index)
            nextCalls.push_back(ni);
        }
      }
      std::vector<Inst*> retVals;
      for (size_t bi = 0; bi < origBlocks.size(); bi++) {
        for (const OrigInst& oi : origInsts[bi]) {
          if (oi.op == Op::Arg || oi.op == Op::Phi)
            continue;
          if (oi.op == Op::Br) {
            irEmitBr(f, clB[bi], clB[bIdx[oi.tgt[0]]], oi.loc);
          } else if (oi.op == Op::CondBr) {
            Inst* br = irEmitCondBr(f, clB[bi], iMap[oi.args[0]], clB[bIdx[oi.tgt[0]]], clB[bIdx[oi.tgt[1]]], oi.loc);
            br->aux = oi.aux;
          } else if (oi.op == Op::Ret) {
            irEmitBr(f, clB[bi], after, oi.loc);
            if (f->retVal && !oi.args.empty())
              retVals.push_back(iMap[oi.args[0]]);
          } else {
            Inst* ni = iMap[oi.i];
            if (ni->op == Op::Const && oi.op != Op::Const)
              continue;
            for (Inst* oa : oi.args)
              addArg(ni, iMap[oa]);
            if (oi.op == Op::Safepoint && callSp) {
              for (Inst* ca : callSp->args) {
                if (ca == c)
                  continue;
                bool dup = false;
                for (Inst* ex : ni->args)
                  if (ex == ca) {
                    dup = true;
                    break;
                  }
                if (!dup)
                  addArg(ni, ca);
              }
            }
          }
        }
      }
      for (size_t bi = 0; bi < origBlocks.size(); bi++) {
        const auto& ops = origPreds[bi];
        for (const OrigInst& oi : origInsts[bi]) {
          if (oi.op != Op::Phi)
            break;
          Inst* np = iMap[oi.i];
          for (u32 pi = 0; pi < clB[bi]->preds.n; pi++) {
            Block* cp = clB[bi]->preds[pi];
            u32 srcIdx = 0;
            for (size_t k = 0; k < ops.size(); k++)
              if (clB[bIdx[ops[k]]] == cp) {
                srcIdx = (u32)k;
                break;
              }
            addArg(np, iMap[oi.args[srcIdx]]);
          }
        }
      }
      irEmitBr(f, cb, clB[0], IRFunc::zeroLoc);
      if (f->retVal && !retVals.empty()) {
        Inst* res = retVals[0];
        if (retVals.size() > 1) {
          Inst* phi = f->A.make<Inst>();
          phi->op = Op::Phi;
          phi->ty = c->ty;
          phi->id = f->nextId++;
          phi->bb = after;
          for (Inst* rv : retVals)
            addArg(phi, rv);
          after->insts.push(nullptr);
          for (u32 k = after->insts.n - 1; k > 0; k--)
            after->insts[k] = after->insts[k - 1];
          after->insts[0] = phi;
          res = phi;
        }
        replaceAllUses(c, res);
      }
      if (callSp)
        killInst(callSp);
      killInst(c);
    }
    workCalls = std::move(nextCalls);
  }
}

// Generic 1-iteration loop peeling for single-entry hot loops (hoists invariant guards, shapes, slots, and globals).
[[gnu::noinline, gnu::cold]] inline void vmPeelHotLoop(IRFunc* f) {
  u32 nb = f->blocks.n;
  if (nb < 3 || nb > 256)
    return;
  std::unordered_map<Block*, u32> bId;
  bId.reserve(nb * 2);
  for (u32 i = 0; i < nb; i++)
    bId[f->blocks[i]] = i;
  constexpr u32 W = 4;
  std::vector<u64> dom((size_t)nb * W, ~0ULL);
  for (u32 w = 0; w < W; w++)
    dom[w] = 0;
  dom[0] = 1ULL;
  for (bool chg = true; chg;) {
    chg = false;
    for (u32 i = 1; i < nb; i++) {
      Block* b = f->blocks[i];
      if (b->preds.n == 0)
        continue;
      u64 nd[W] = {~0ULL, ~0ULL, ~0ULL, ~0ULL};
      bool anyP = false;
      for (u32 pi = 0; pi < b->preds.n; pi++) {
        u32 p = bId[b->preds[pi]];
        if (!(dom[(size_t)p * W + (p >> 6)] & (1ULL << (p & 63))))
          continue;
        anyP = true;
        for (u32 w = 0; w < W; w++)
          nd[w] &= dom[(size_t)p * W + w];
      }
      if (!anyP)
        continue;
      nd[i >> 6] |= 1ULL << (i & 63);
      for (u32 w = 0; w < W; w++) {
        if (dom[(size_t)i * W + w] != nd[w]) {
          dom[(size_t)i * W + w] = nd[w];
          chg = true;
        }
      }
    }
  }
  auto dominates = [&](u32 a, u32 b) -> bool { return (dom[(size_t)b * W + (a >> 6)] & (1ULL << (a & 63))) != 0; };

  for (u32 hi = 1; hi < nb; hi++) {
    Block* H = f->blocks[hi];
    std::vector<u32> latches;
    for (u32 pi = 0; pi < H->preds.n; pi++) {
      u32 p = bId[H->preds[pi]];
      if (dominates(hi, p))
        latches.push_back(p);
    }
    if (latches.empty() || latches.size() == H->preds.n)
      continue;
    std::vector<u8> inL(nb, 0);
    std::vector<u32> loopVec;
    inL[hi] = 1;
    loopVec.push_back(hi);
    for (u32 l : latches)
      if (!inL[l]) {
        inL[l] = 1;
        loopVec.push_back(l);
      }
    for (size_t qi = 1; qi < loopVec.size(); qi++) {
      Block* cur = f->blocks[loopVec[qi]];
      for (u32 pi = 0; pi < cur->preds.n; pi++) {
        u32 p = bId[cur->preds[pi]];
        if (!inL[p]) {
          inL[p] = 1;
          loopVec.push_back(p);
        }
      }
    }
    if (loopVec.size() > 48)
      continue;
    bool ok = true, hasCall = false;
    std::unordered_set<Inst*> loopDefs;
    for (u32 bi : loopVec) {
      Block* b = f->blocks[bi];
      if (bi != hi) {
        for (u32 pi = 0; pi < b->preds.n; pi++)
          if (!inL[bId[b->preds[pi]]])
            ok = false;
      }
      for (u32 si = 0; si < b->succs.n; si++) {
        Block* s = b->succs[si];
        if (!inL[bId[s]] && s->insts.n > 0 && s->insts[0]->op == Op::Phi)
          ok = false;
      }
      for (u32 ii = 0; ii < b->insts.n && ok; ii++) {
        Inst* ins = b->insts[ii];
        if (ins->dead)
          continue;
        if (ins->op == Op::Phi || ins->op == Op::Slot || ins->op == Op::Arg ||
            ins->op == Op::Switch || ins->op == Op::JumpTable || ins->op == Op::CountBr)
          ok = false;
        if (ins->op == Op::Call)
          hasCall = true;
        loopDefs.insert(ins);
      }
      if (!ok)
        break;
    }
    if (!ok || !hasCall)
      continue;
    std::vector<u8> inC = inL;
    std::vector<u32> cloneVec = loopVec;
    for (bool added = true; added;) {
      added = false;
      for (u32 bi = 0; bi < nb; bi++) {
        if (inC[bi])
          continue;
        Block* b = f->blocks[bi];
        if (b->preds.n != 1 || !inC[bId[b->preds[0]]])
          continue;
        bool usesDef = false, badOp = false;
        for (u32 ii = 0; ii < b->insts.n; ii++) {
          Inst* ins = b->insts[ii];
          if (ins->dead)
            continue;
          if (ins->op == Op::Phi || ins->op == Op::Slot || ins->op == Op::Arg ||
              ins->op == Op::Switch || ins->op == Op::JumpTable || ins->op == Op::CountBr)
            badOp = true;
          for (u32 ai = 0; ai < ins->args.n; ai++)
            if (loopDefs.count(ins->args[ai]))
              usesDef = true;
        }
        if (usesDef && !badOp && cloneVec.size() < 64) {
          inC[bi] = 1;
          cloneVec.push_back(bi);
          for (u32 ii = 0; ii < b->insts.n; ii++)
            if (!b->insts[ii]->dead)
              loopDefs.insert(b->insts[ii]);
          added = true;
        }
      }
    }
    for (u32 bi : cloneVec) {
      Block* b = f->blocks[bi];
      for (u32 si = 0; si < b->succs.n; si++) {
        Block* s = b->succs[si];
        if (!inC[bId[s]] && s->insts.n > 0 && s->insts[0]->op == Op::Phi)
          ok = false;
      }
    }
    for (u32 bi = 0; bi < nb && ok; bi++) {
      if (inC[bi])
        continue;
      Block* b = f->blocks[bi];
      for (u32 ii = 0; ii < b->insts.n && ok; ii++) {
        Inst* ins = b->insts[ii];
        if (ins->dead)
          continue;
        for (u32 ai = 0; ai < ins->args.n; ai++)
          if (loopDefs.count(ins->args[ai])) {
            ok = false;
            break;
          }
      }
    }
    if (!ok)
      continue;

    std::unordered_map<Block*, Block*> clB;
    for (u32 bi : cloneVec)
      clB[f->blocks[bi]] = f->newBlock(nullptr);
    std::unordered_map<Inst*, Inst*> iMap;
    for (u32 bi : cloneVec) {
      Block *ob = f->blocks[bi], *nb2 = clB[ob];
      for (u32 ii = 0; ii < ob->insts.n; ii++) {
        Inst* ins = ob->insts[ii];
        if (ins->dead || ins->op == Op::Br || ins->op == Op::CondBr)
          continue;
        Inst* ni = f->emitEnd(nb2, ins->op, ins->ty, ins->loc);
        ni->size = ins->size;
        ni->sign = ins->sign;
        ni->vol = ins->vol;
        ni->ptr = ins->ptr;
        ni->tc = ins->tc;
        ni->imm = ins->imm;
        ni->aux = ins->aux;
        iMap[ins] = ni;
      }
    }
    auto mapTgt = [&](Block* t) -> Block* {
      if (t == H)
        return H;
      auto it = clB.find(t);
      return it != clB.end() ? it->second : t;
    };
    for (u32 bi : cloneVec) {
      Block *ob = f->blocks[bi], *nb2 = clB[ob];
      for (u32 ii = 0; ii < ob->insts.n; ii++) {
        Inst* ins = ob->insts[ii];
        if (ins->dead)
          continue;
        if (ins->op == Op::Br) {
          irEmitBr(f, nb2, mapTgt(ins->tgt[0]), ins->loc);
        } else if (ins->op == Op::CondBr) {
          Inst* c = iMap.count(ins->args[0]) ? iMap[ins->args[0]] : ins->args[0];
          Inst* br = irEmitCondBr(f, nb2, c, mapTgt(ins->tgt[0]), mapTgt(ins->tgt[1]), ins->loc);
          br->aux = ins->aux;
        } else {
          Inst* ni = iMap[ins];
          for (u32 ai = 0; ai < ins->args.n; ai++) {
            Inst* a = ins->args[ai];
            addArg(ni, iMap.count(a) ? iMap[a] : a);
          }
        }
      }
    }
    Block* peelH = clB[H];
    std::vector<Block*> extPreds;
    for (u32 pi = 0; pi < H->preds.n; pi++) {
      Block* p = H->preds[pi];
      if (!inL[bId[p]] && !clB.count(p)) {
        bool isNewPeel = false;
        for (const auto& kv : clB)
          if (kv.second == p) {
            isNewPeel = true;
            break;
          }
        if (!isNewPeel)
          extPreds.push_back(p);
      }
    }
    for (Block* p : extPreds) {
      Inst* t = p->term();
      if (t) {
        if (t->tgt[0] == H)
          t->tgt[0] = peelH;
        if (t->op == Op::CondBr && t->tgt[1] == H)
          t->tgt[1] = peelH;
      }
      for (u32 si = 0; si < p->succs.n; si++)
        if (p->succs[si] == H)
          p->succs[si] = peelH;
      for (u32 pi = 0; pi < H->preds.n; pi++)
        if (H->preds[pi] == p) {
          for (u32 k = pi + 1; k < H->preds.n; k++)
            H->preds[k - 1] = H->preds[k];
          H->preds.n--;
          peelH->preds.push(p);
          break;
        }
    }
    break;
  }
}

// Shared fixed-width IT_VF64 SIMD helpers
alignas(64) inline constexpr double kVmVecRampF64[8] = {0.0, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0};

inline u32 vmSimdF64Lanes(const Target& T, u32 requiredCaps = 0) {
  if (!(T.features & FT_VEC) || !T.vec.bytes || T.vec.words)
    return 0;
  u32 bytes = T.vec.width(IT_VF64);
  if (bytes < 16 || (bytes & 7u) != 0 || bytes > sizeof(kVmVecRampF64))
    return 0;
  if ((T.vec.caps[IT_VF64 - IT_V8] & requiredCaps) != requiredCaps)
    return 0;
  return bytes / 8;
}

inline Inst* vmEmitVLoad(IRFunc* f, Block* b, Inst* addr, u32 lanes, u8 tc = TC_ANY, u8 elemSize = 8,
                         u8 vecTy = IT_VF64) {
  Inst* vl = f->emitEnd(b, Op::VLoad, vecTy, IRFunc::zeroLoc, addr, f->emitConstEnd(b, (i64)lanes, IT_W));
  vl->size = elemSize;
  vl->tc = tc;
  return vl;
}

inline Inst* vmEmitVStore(IRFunc* f, Block* b, Inst* addr, Inst* val, u32 lanes, u8 tc = TC_ANY, u8 elemSize = 8) {
  Inst* vs = f->emitEnd(b, Op::VStore, IT_VOID, IRFunc::zeroLoc, addr, val, f->emitConstEnd(b, (i64)lanes, IT_W));
  vs->size = elemSize;
  vs->tc = tc;
  return vs;
}

inline Inst* vmEmitVSplatF64(IRFunc* f, Block* b, Inst* scalar) {
  return f->emitEnd(b, Op::VSplat, IT_VF64, IRFunc::zeroLoc, scalar);
}

inline Inst* vmEmitVSplatF64(IRFunc* f, Block* b, double d) {
  return vmEmitVSplatF64(f, b, f->emitConstEnd(b, (i64)vmF64Bits(d), IT_F64));
}

inline Inst* vmEmitVPack2(IRFunc* f, Block* b, Inst* a, Inst* y, u8 vecTy = IT_VF64) {
  return f->emitEnd(b, Op::VPack, vecTy, IRFunc::zeroLoc, a, y);
}

inline Inst* vmEmitVPack4(IRFunc* f, Block* b, Inst* a0, Inst* a1, Inst* a2, Inst* a3, u8 vecTy = IT_VF64) {
  Inst* p = f->emitEnd(b, Op::VPack, vecTy, IRFunc::zeroLoc, a0, a1);
  addArg(p, a2);
  addArg(p, a3);
  return p;
}

inline Inst* vmEmitVExtract(IRFunc* f, Block* b, Inst* v, i64 lane, u8 ty = IT_F64, u8 sz = 8) {
  Inst* e = f->emitEnd(b, Op::VExtract, ty, IRFunc::zeroLoc, v);
  e->size = sz;
  e->imm = lane;
  return e;
}

inline Inst* vmEmitVecRampF64(IRFunc* f, Block* b, u32 lanes, u8 tc = TC_RO) {
  Inst* addr = f->emitConstEnd(b, (i64)(uintptr_t)kVmVecRampF64, IT_W);
  return vmEmitVLoad(f, b, addr, lanes, tc, 8, IT_VF64);
}

inline Inst* vmEmitVRedFAdd(IRFunc* f, Block* b, const Target& T, Inst* vec, u32 lanes, u8 spillTc = TC_FLOAT + 3) {
  if (T.vec.caps[IT_VF64 - IT_V8] & VC_RED) {
    Inst* r = f->emitEnd(b, Op::VRed, IT_F64, IRFunc::zeroLoc, vec, f->emitConstEnd(b, (i64)lanes, IT_W));
    r->imm = (i64)Op::FAdd;
    return r;
  }
  u32 bytes = lanes * 8;
  u32 sIdx = f->slots.n;
  f->slots.push(Slot{bytes, bytes});
  Inst* sp = f->emitEnd(b, Op::Slot, IT_W);
  sp->imm = sIdx;
  vmEmitVStore(f, b, sp, vec, lanes, spillTc, 8);
  Inst* sum = nullptr;
  for (u32 j = 0; j < lanes; j++) {
    Inst* p = j ? f->emitEnd(b, Op::Add, IT_W, IRFunc::zeroLoc, sp, f->emitConstEnd(b, (i64)j * 8, IT_W)) : sp;
    Inst* lv = f->emitEnd(b, Op::Load, IT_F64, IRFunc::zeroLoc, p);
    lv->size = 8;
    lv->tc = spillTc;
    sum = sum ? f->emitEnd(b, Op::FAdd, IT_F64, IRFunc::zeroLoc, sum, lv) : lv;
  }
  return sum;
}

// --- Shared Prioritized Multi-Tier Parallel Async Re-JIT Pool (Tier 2 high / Tier 3 low) ---
// Main thread lowers a bytecode snapshot into an owned IRModule and enqueues it with a heat
// score; lazily scaled background worker threads (each with its own Target and near-text
// JitCodeCache) compile concurrently without global serialization. Main thread polls hasReady
// (single relaxed atomic load) at safe points and installs + patches callers.

struct VmAsyncExport {
  std::string name;
  u64 target = 0;  // VM-defined handle (e.g. JSProto*, LuaProto*, JMethod*)
  u8 kind = 0;     // VM-defined entry kind (0=entry, 1=fast, 2=osr, ...)
  u32 protoEpoch = 0;
  u32 icGen = 0;
  void* ptr = nullptr;
};

struct VmAsyncResult {
  u64 tag = 0;
  u64 epoch = 0;
  u8 tier = 2;
  JitImage img;
  Obj obj;
  std::vector<VmAsyncExport> exports;
  std::shared_ptr<void> user;  // of the job
  bool failed = false;         // there is no code
  bool dropped = false;        // it made place for others, or nobody needs it any more: may be asked for again
};

struct VmAsyncJob {
  std::unique_ptr<VmAsyncResult> res;  // made by enqueue(), which can do without when there is no memory
  u64 tag = 0;
  u64 epoch = 0;
  u64 heat = 0;  // higher heat compiles first within the same priority queue
  u8 tier = 2;
  u8 prio = 0;  // 0 = high (Tier 2 -O2+jitFast), 1 = low (Tier 3 full -O2)
  CompileOptions opt;
  std::unique_ptr<IRModule> M;
  Vec<JitSym> syms;
  std::vector<VmAsyncExport> exports;
  JitCodeCache* codeCache = nullptr;                                  // optional hot/cold arena override (defaults by tier)
  bool singleFuncFast = false;                                        // use jitCompileFunc() fast single-function path when eligible
  std::shared_ptr<void> user;                                         // what the host wants back with the code
  // Called by the thread that compiles it, before and after
  void (*prepare)(IRModule& M, void* user) = nullptr;
  void (*compiled)(const IRModule& M, Obj& o, void* user) = nullptr;
  // Runs in place of the compilation of M, and hands over what it made itself: nothing comes back by drainReady()
  std::function<void(Target& T)> run;
  // Runs off-thread on the worker before jitCompileIR() to lower an immutable bytecode+VmCacheIR snapshot into M
  std::function<bool(const Target& T, VmAsyncJob& job)> lower;
  std::shared_ptr<std::atomic<bool>> stop;  // of run: set when the threads have to end
  bool mayReplace = false;  // with a full queue, one that is less hot

  void addSym(const char* name, void* addr) {
    size_t n = std::strlen(name);
    char* cp = (char*)M->A.alloc(n + 1, 1);
    std::memcpy(cp, name, n + 1);
    syms.push(JitSym{cp, addr});
  }
  void copySyms(const Vec<JitSym>& src) {
    for (u32 i = 0; i < src.n; i++)
      addSym(src[i].name, src[i].addr);
  }
  void addExport(const char* name, u64 target = 0, u8 kind = 0, u32 protoEpoch = 0, u32 icGen = 0) {
    exports.push_back(VmAsyncExport{name, target, kind, protoEpoch, icGen, nullptr});
  }
};

struct VmAsyncJit {
  JitCodeCache cache;      // hot T2/T3 near-text W^X cache (optimal iTLB density)
  JitCodeCache coldCache;  // cold T1/baseline/stub cache (keeps hot loops dense in I-cache)
  std::atomic<bool> hasReady{false};
  std::atomic<u32> pending{0};
  std::atomic<u32> active{0};
  std::atomic<u64> completed{0};
  inline static std::atomic<u32> rejected{0};  // compiled code with errors, in the whole process
  std::atomic<u64> dropped{0};
  bool enabled = true;

  static constexpr size_t kMaxPending = 64;

  explicit VmAsyncJit(bool allowWide = true, u32 maxWorkers = 0) : allowWide_(allowWide) {
    if (maxWorkers) {
      maxWorkers_ = maxWorkers;
    } else {
      u32 cpus = vmAvailableCpus();
      maxWorkers_ = cpus <= 2u ? 1u : std::min<u32>(4u, cpus - 1u);
    }
    maxPending_ = std::max<size_t>(32u, (size_t)maxWorkers_ * 16u);
    coldCache.chunkBytes = 1ull << 20;
  }
  VmAsyncJit(const VmAsyncJit&) = delete;
  VmAsyncJit& operator=(const VmAsyncJit&) = delete;
  ~VmAsyncJit() { shutdown(); }

  u32 maxWorkers() const { return maxWorkers_; }
  size_t maxPending() const { return maxPending_; }

  void shutdown() {
    std::vector<VmThread> toJoin;
    {
      std::lock_guard<std::mutex> lk(mu_);
      stop_ = true;
      for (const auto& stop : running_)
        stop->store(true, std::memory_order_relaxed);
      highQ_.clear();
      lowQ_.clear();
      pending.store(0, std::memory_order_relaxed);
      toJoin.swap(workers_);
    }
    cv_.notify_all();
    for (auto& th : toJoin)
      th.join();
  }

  bool enqueue(std::unique_ptr<VmAsyncJob> job) {
    if (!enabled || !job || !(job->M || job->run || job->lower))
      return false;
    if (!job->run && !job->res) {
      job->res.reset(new (std::nothrow) VmAsyncResult);
      if (!job->res)
        return false;
    }
    std::lock_guard<std::mutex> lk(mu_);
    if (!stop_ && job->mayReplace && highQ_.size() + lowQ_.size() >= maxPending_)
      dropColdest(job->heat);
    size_t qsz = highQ_.size() + lowQ_.size();
    if (stop_ || qsz >= maxPending_ || (job->prio > 0 && qsz >= maxPending_ / 2)) {
      dropped.fetch_add(1, std::memory_order_relaxed);
      return false;
    }
    const size_t newQ = qsz + 1;
    // Lazily scale worker threads up to maxWorkers_ as queued+active work demands it.
    if ((workers_.empty() || (workers_.size() < maxWorkers_ && newQ + active_ > workers_.size())) &&
        !VmThread::start(workers_, [this]() { workerLoop(); }) && workers_.empty()) {
      dropped.fetch_add(1, std::memory_order_relaxed);
      return false;
    }
    if (job->prio == 0)
      highQ_.push_back(std::move(job));
    else
      lowQ_.push_back(std::move(job));
    pending.store((u32)newQ, std::memory_order_relaxed);
    cv_.notify_one();
    return true;
  }

  // How hot the job is that a hotter one can replace
  u64 coldest() {
    std::lock_guard<std::mutex> lk(mu_);
    u64 least = ~0ull;
    for (const auto* q : {&lowQ_, &highQ_})
      for (const auto& job : *q)
        if (job->M)
          least = std::min(least, job->heat);
    return least;
  }

  bool drainReady(std::vector<std::unique_ptr<VmAsyncResult>>& out) {
    if (!hasReady.load(std::memory_order_acquire))
      return false;
    std::lock_guard<std::mutex> lk(mu_);
    for (auto& r : doneQ_)
      out.push_back(std::move(r));
    doneQ_.clear();
    hasReady.store(false, std::memory_order_relaxed);
    return !out.empty();
  }

  void flush() {
    std::unique_lock<std::mutex> lk(mu_);
    if (workers_.empty())
      return;
    doneCv_.wait(lk, [&]() { return highQ_.empty() && lowQ_.empty() && active_ == 0; });
  }

private:
  static std::unique_ptr<VmAsyncResult> noResult(VmAsyncJob& job) {
    auto res = std::move(job.res);
    res->tag = job.tag;
    res->epoch = job.epoch;
    res->exports = std::move(job.exports);
    res->user = std::move(job.user);
    return res;
  }
  void dropColdest(u64 heat) {
    for (auto* q : {&lowQ_, &highQ_}) {
      const auto it = std::min_element(q->begin(), q->end(), [](const auto& a, const auto& b) { return (a->M ? a->heat : ~0ull) < (b->M ? b->heat : ~0ull); });
      if (it == q->end() || !(*it)->M || (*it)->heat >= heat)
        continue;
      doneQ_.push_back(noResult(**it));
      doneQ_.back()->dropped = true;
      hasReady.store(true, std::memory_order_release);
      dropped.fetch_add(1, std::memory_order_relaxed);
      q->erase(it);
      return;
    }
  }
  static std::unique_ptr<VmAsyncJob> popHottest(std::deque<std::unique_ptr<VmAsyncJob>>& q) {
    size_t best = 0;
    u64 bestHeat = q[0]->heat;
    for (size_t i = 1; i < q.size(); i++) {
      if (q[i]->heat > bestHeat) {
        bestHeat = q[i]->heat;
        best = i;
      }
    }
    std::unique_ptr<VmAsyncJob> job = std::move(q[best]);
    // Shift left and pop_back to preserve FIFO order among equal-heat jobs (works on krnl's deque too).
    for (size_t i = best + 1; i < q.size(); ++i)
      q[i - 1] = std::move(q[i]);
    q.pop_back();
    return job;
  }

  [[gnu::noinline]] static bool loadSingleFuncTrapped(JitImage& img, Obj& o, Target& T, const Vec<JitSym>* syms,
                                                      JitCodeCache* dstCache, StrBuf* err) {
    resetDiagErrors();
    jmp_buf jb;
    setFatalTrap(&jb, err);
    bool ok = false;
    if (setjmp(jb) == 0) {
      img.load(o, T, false, nullptr, syms, dstCache);
      ok = true;
    }
    clearFatalTrap();
    return ok;
  }

  void workerLoop() {
    std::unique_ptr<Target> T = vmMakeHostTarget(allowWide_);
    for (;;) {
      std::unique_ptr<VmAsyncJob> job;
      {
        std::unique_lock<std::mutex> lk(mu_);
        cv_.wait(lk, [&]() { return stop_ || !highQ_.empty() || !lowQ_.empty(); });
        if (stop_)
          return;
        job = !highQ_.empty() ? popHottest(highQ_) : popHottest(lowQ_);
        pending.store((u32)(highQ_.size() + lowQ_.size()), std::memory_order_relaxed);
        active_++;
        active.store(active_, std::memory_order_relaxed);
        if (job->stop)
          running_.push_back(job->stop);
      }
      std::unique_ptr<VmAsyncResult> res;
      if (job->run) {
        if (T)
          job->run(*T);
        job->run = nullptr;
      } else {
        if (T && !job->M && job->lower) {
          if (!job->lower(*T, *job))
            job->M.reset();
          job->lower = nullptr;
        }
        if (T && job->M) {
          res = std::move(job->res);
          res->tag = job->tag;
          res->epoch = job->epoch;
          res->tier = job->tier;
          res->exports = std::move(job->exports);
          res->user = std::move(job->user);
          StrBuf err;
          job->opt.stop = &stop_;
          if (job->prepare)
            job->prepare(*job->M, res->user.get());
          JitCodeCache* dstCache = job->codeCache ? job->codeCache : (job->tier <= 1 ? &coldCache : &cache);
          bool compiledOk = vmWithStack([&] {
            bool ok = false;
            if (job->singleFuncFast && !job->opt.verifyIr && !job->opt.dumpIr && !job->opt.debug &&
                (job->opt.tierFast || job->opt.baseline)) {
              IRFunc* singleF = nullptr;
              for (u32 fi = 0; fi < job->M->funcs.n; fi++)
                if (job->M->funcs[fi] && job->M->funcs[fi]->blocks.n) {
                  if (singleF) {
                    singleF = nullptr;
                    break;
                  }
                  singleF = job->M->funcs[fi];
                }
              if (singleF) {
                if (!job->opt.contract)
                  singleF->contract = 0;
                int sfOpt = job->opt.tierFast ? -2 : -1;
                if (jitCompileFunc(*job->M, singleF, *T, res->obj, sfOpt))
                  ok = loadSingleFuncTrapped(res->img, res->obj, *T, &job->syms, dstCache, &err);
              }
            }
            if (!ok)
              ok = jitCompileIR(*job->M, *T, job->opt, res->img, res->obj, &err, &job->syms, nullptr, dstCache);
            return ok;
          });
          if (compiledOk) {
            if (job->compiled)
              job->compiled(*job->M, res->obj, res->user.get());
            res->obj.ir = nullptr;
            for (auto& ex : res->exports)
              ex.ptr = res->img.lookup(res->obj, ex.name.c_str());
          } else {
            res->failed = true;
            // What is stopped leaves without a text
            if (err.buf.n && !job->M->stopped()) {
              fprintf(stderr, "jit: a thread found an error in %s: %s\n", res->exports.empty() ? "code" : res->exports[0].name.c_str(), err.c_str());
              rejected.fetch_add(1, std::memory_order_relaxed);
            }
            if (stop_)
              res.reset();
          }
        }
      }
      {
        std::lock_guard<std::mutex> lk(mu_);
        if (res) {
          doneQ_.push_back(std::move(res));
          hasReady.store(true, std::memory_order_release);
          completed.fetch_add(!doneQ_.back()->failed, std::memory_order_relaxed);
        }
        if (job->stop)
          running_.erase(std::find(running_.begin(), running_.end(), job->stop));
        active_--;
        active.store(active_, std::memory_order_relaxed);
      }
      doneCv_.notify_all();
    }
  }

  bool allowWide_ = true;
  u32 maxWorkers_ = 1;
  size_t maxPending_ = 32;
  std::atomic<bool> stop_{false};
  u32 active_ = 0;
  std::mutex mu_;
  std::condition_variable cv_;
  std::condition_variable doneCv_;
  std::deque<std::unique_ptr<VmAsyncJob>> highQ_;
  std::deque<std::unique_ptr<VmAsyncJob>> lowQ_;
  std::vector<std::unique_ptr<VmAsyncResult>> doneQ_;
  std::vector<std::shared_ptr<std::atomic<bool>>> running_;  // VmAsyncJob::stop of the jobs that run
  std::vector<VmThread> workers_;
};
