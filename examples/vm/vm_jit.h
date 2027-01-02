// rivr - shared JIT and IR-building helpers for example VMs
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include "codegen/jit.h"
#include "codegen/target.h"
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
bool vmWithStack(Fn& fn) {
#if (defined(__linux__) && !defined(__hppa__)) || defined(__APPLE__)
  constexpr size_t kNeeded = 1u << 20, kOther = 8u << 20;
  const uintptr_t end = vmGetStackLimit(0);
  if (end && vmCurrentStackPtr() - end < kNeeded) {
    struct Job {
      Fn& fn;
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

  [[gnu::noinline]] Inst* cW(Block* b, i64 v) const { return f->emitConstEnd(b, v, IT_W); }
  [[gnu::noinline]] Inst* cVal(Block* b, i64 v) const { return f->emitConstEnd(b, v, kVmValTy); }
  [[gnu::noinline]] Inst* cF(Block* b, double d) const { return f->emitConstEnd(b, (i64)vmF64Bits(d), IT_F64); }
  [[gnu::noinline]] Inst* cF32(Block* b, float v) const {
    u32 u = 0;
    std::memcpy(&u, &v, sizeof(u));
    return f->emitConstEnd(b, (i64)u, IT_F32);
  }
  [[gnu::noinline]] Inst* arg(Block* b, u32 i, u8 ty = IT_W) const {
    Inst* a = f->emitEnd(b, Op::Arg, ty);
    a->imm = i;
    return a;
  }
  [[gnu::noinline]] Inst* slot(Block* b, u32 bytes = 8, u32 align = 8) const {
    u32 idx = f->slots.n;
    f->slots.push(Slot{bytes, align});
    Inst* s = f->emitEnd(b, Op::Slot, IT_W);
    s->imm = idx;
    return s;
  }
  [[gnu::noinline]] Inst* ld(Block* b, Inst* p, u8 ty = IT_W, u8 tc = TC_ANY, u8 sz = 8, bool sgn = false) const {
    Inst* i = f->emitEnd(b, Op::Load, ty, IRFunc::zeroLoc, p);
    i->size = sz;
    i->sign = sgn;
    i->tc = tc;
    return i;
  }
  [[gnu::noinline]] void st(Block* b, Inst* p, Inst* v, u8 tc = TC_ANY, u8 sz = 8) const {
    Inst* i = f->emitEnd(b, Op::Store, IT_VOID, IRFunc::zeroLoc, p, v);
    i->size = sz;
    i->tc = tc;
  }
  [[gnu::noinline]] Inst* ldOff(Block* b, Inst* base, i64 off, u8 ty = IT_W, u8 tc = TC_ANY, u8 sz = 8,
                                bool sgn = false) const {
    Inst* p = off ? bin(b, Op::Add, IT_W, base, cW(b, off)) : base;
    return ld(b, p, ty, tc, sz, sgn);
  }
  [[gnu::noinline]] void stOff(Block* b, Inst* base, i64 off, Inst* v, u8 tc = TC_ANY, u8 sz = 8) const {
    Inst* p = off ? bin(b, Op::Add, IT_W, base, cW(b, off)) : base;
    st(b, p, v, tc, sz);
  }
  [[gnu::noinline]] Inst* elemPtr(Block* b, Inst* base, Inst* idx, u32 sh = 3) const {
    Inst* off = sh ? bin(b, Op::Shl, IT_W, idx, cW(b, sh)) : idx;
    return bin(b, Op::Add, IT_W, base, off);
  }
  [[gnu::noinline]] Inst* ext(Block* b, Op op, Inst* x, u32 bits = 32) const {
    Inst* r = f->emitEnd(b, op, IT_W, IRFunc::zeroLoc, x);
    r->imm = bits;
    return r;
  }
  [[gnu::noinline]] Inst* fToI(Block* b, Inst* x, bool sgn = true, u8 ty = IT_W) const {
    Inst* r = f->emitEnd(b, Op::FToI, ty, IRFunc::zeroLoc, x);
    r->sign = sgn;
    return r;
  }
  [[gnu::noinline]] Inst* iToF(Block* b, Inst* x, bool sgn = true, u8 ty = IT_F64) const {
    Inst* r = f->emitEnd(b, Op::IToF, ty, IRFunc::zeroLoc, x);
    r->sign = sgn;
    return r;
  }
  [[gnu::noinline]] Inst* un(Block* b, Op op, u8 ty, Inst* a) const {
    return f->emitEnd(b, op, ty, IRFunc::zeroLoc, a);
  }
  [[gnu::noinline]] Inst* bin(Block* b, Op op, u8 ty, Inst* a, Inst* y) const {
    return f->emitEnd(b, op, ty, IRFunc::zeroLoc, a, y);
  }
  [[gnu::noinline]] Inst* binC(Block* b, Op op, Inst* a, i64 imm) const {
    return bin(b, op, IT_W, a, cW(b, imm));
  }
  [[gnu::noinline]] Inst* flagMaskZero(Block* b, Inst* fl, i64 mask) const {
    return binC(b, Op::Eq, binC(b, Op::And, fl, mask), 0);
  }
  [[gnu::noinline]] Inst* cmp(Block* b, Op op, Inst* a, Inst* y) const {
    return f->emitEnd(b, op, IT_W, IRFunc::zeroLoc, a, y);
  }
  [[gnu::noinline]] Inst* sel(Block* b, Inst* c, Inst* t, Inst* e, u8 ty = IT_W) const {
    return f->emitEnd(b, Op::Select, ty, IRFunc::zeroLoc, c, t, e);
  }
  [[gnu::noinline]] Inst* ldPtr(Block* b, Inst* p, u8 tc = TC_ANY) const {
    return ld(b, p, IT_W, tc, kVmPtrSz, false);
  }
  [[gnu::noinline]] void stPtr(Block* b, Inst* p, Inst* v, u8 tc = TC_ANY) const {
    st(b, p, v, tc, kVmPtrSz);
  }
  [[gnu::noinline]] Inst* ldOffPtr(Block* b, Inst* base, i64 off, u8 tc = TC_ANY) const {
    return ldOff(b, base, off, IT_W, tc, kVmPtrSz, false);
  }
  [[gnu::noinline]] void stOffPtr(Block* b, Inst* base, i64 off, Inst* v, u8 tc = TC_ANY) const {
    stOff(b, base, off, v, tc, kVmPtrSz);
  }
  [[gnu::noinline]] Inst* ldVal(Block* b, Inst* p, u8 tc = TC_ANY) const {
    return ld(b, p, kVmValTy, tc, 8, false);
  }
  [[gnu::noinline]] void stVal(Block* b, Inst* p, Inst* v, u8 tc = TC_ANY) const {
    st(b, p, v, tc, 8);
  }
  [[gnu::noinline]] Inst* ldOffVal(Block* b, Inst* base, i64 off, u8 tc = TC_ANY) const {
    return ldOff(b, base, off, kVmValTy, tc, 8, false);
  }
  [[gnu::noinline]] void stOffVal(Block* b, Inst* base, i64 off, Inst* v, u8 tc = TC_ANY) const {
    stOff(b, base, off, v, tc, 8);
  }
  [[gnu::noinline]] Inst* truncW(Block* b, Inst* x) const {
    if constexpr (kVmIs64)
      return x;
    return x->ty == IT_W ? x : f->emitEnd(b, Op::Trunc64, IT_W, IRFunc::zeroLoc, x);
  }
  [[gnu::noinline]] Inst* zext64(Block* b, Inst* x) const {
    if constexpr (kVmIs64)
      return x;
    if (x->ty == kVmValTy)
      return x;
    Inst* r = f->emitEnd(b, Op::Ext64, kVmValTy, IRFunc::zeroLoc, x);
    r->sign = false;
    return r;
  }
  [[gnu::noinline]] Inst* sext64(Block* b, Inst* x) const {
    if constexpr (kVmIs64)
      return x;
    if (x->ty == kVmValTy)
      return x;
    Inst* r = f->emitEnd(b, Op::Ext64, kVmValTy, IRFunc::zeroLoc, x);
    r->sign = true;
    return r;
  }
  [[gnu::noinline]] Inst* bitcastW(Block* b, Inst* v) const { return un(b, Op::Bitcast, IT_W, v); }
  [[gnu::noinline]] Inst* bitcastVal(Block* b, Inst* v) const { return un(b, Op::Bitcast, kVmValTy, v); }
  [[gnu::noinline]] Inst* bitcastF(Block* b, Inst* v) const { return un(b, Op::Bitcast, IT_F64, v); }
  [[gnu::noinline]] Inst* phi2(Block* b, u8 ty, Inst* a, Inst* y) const {
    Inst* p = f->emitEnd(b, Op::Phi, ty);
    addArg(p, a);
    addArg(p, y);
    return p;
  }
  [[gnu::noinline]] Inst* phi3(Block* b, u8 ty, Inst* a, Inst* y, Inst* z) const {
    Inst* p = f->emitEnd(b, Op::Phi, ty);
    addArg(p, a);
    addArg(p, y);
    addArg(p, z);
    return p;
  }
  [[gnu::noinline]] Inst* phiN(Block* b, const std::vector<Inst*>& vals, u8 ty = IT_W) const {
    Inst* p = f->emitEnd(b, Op::Phi, ty);
    for (Inst* v : vals)
      addArg(p, v);
    return p;
  }
  [[gnu::noinline]] Inst* call(Block* b, u32 idx, u8 retTy, std::initializer_list<Inst*> args) const {
    Inst* c = f->emitEnd(b, Op::Call, retTy);
    c->imm = idx;
    for (Inst* a : args)
      addArg(c, a);
    return c;
  }
  [[gnu::noinline]] Inst* callVec(Block* b, u32 idx, u8 retTy, const std::vector<Inst*>& args) const {
    Inst* c = f->emitEnd(b, Op::Call, retTy);
    c->imm = idx;
    for (Inst* a : args)
      addArg(c, a);
    return c;
  }
  [[gnu::noinline]] Inst* br(Block* from, Block* to) const { return irEmitBr(f, from, to, IRFunc::zeroLoc); }
  [[gnu::noinline]] Inst* condBr(Block* from, Inst* c, Block* t, Block* e, u32 prob = 0) const {
    return vmEmitCondBrProb(f, from, c, t, e, prob);
  }
  [[gnu::noinline]] Inst* ret(Block* b, Inst* v = nullptr) const {
    return v ? f->emitEnd(b, Op::Ret, IT_VOID, IRFunc::zeroLoc, v) : f->emitEnd(b, Op::Ret, IT_VOID, IRFunc::zeroLoc);
  }
  [[gnu::noinline]] Inst* safepoint(Block* b, u32 id, std::initializer_list<Inst*> args) const {
    Inst* s = f->emitEnd(b, Op::Safepoint, IT_VOID);
    s->imm = (i64)id;
    for (Inst* a : args)
      addArg(s, a);
    return s;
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
  [[gnu::noinline]] void emitGcFrameUnlink(Block* b, void* topAddr, Inst* prev, u8 topTc) const {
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
};

struct VmAsyncJob {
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
  void (*compiled)(const IRModule& M, Obj& o, void* user) = nullptr;  // called by the thread that compiled it
  // Runs in place of the compilation of M, and hands over what it made itself: nothing comes back by drainReady()
  std::function<void(Target& T)> run;
  // Runs off-thread on the worker before jitCompileIR() to lower an immutable bytecode+VmCacheIR snapshot into M
  std::function<bool(const Target& T, VmAsyncJob& job)> lower;
  std::shared_ptr<std::atomic<bool>> stop;  // of run: set when the threads have to end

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
    std::lock_guard<std::mutex> lk(mu_);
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
          res = std::make_unique<VmAsyncResult>();
          res->tag = job->tag;
          res->epoch = job->epoch;
          res->tier = job->tier;
          res->exports = std::move(job->exports);
          res->user = std::move(job->user);
          StrBuf err;
          job->opt.stop = &stop_;
          JitCodeCache* dstCache = job->codeCache ? job->codeCache : (job->tier <= 1 ? &coldCache : &cache);
          bool compiledOk = false;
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
                compiledOk = loadSingleFuncTrapped(res->img, res->obj, *T, &job->syms, dstCache, &err);
            }
          }
          if (!compiledOk)
            compiledOk = jitCompileIR(*job->M, *T, job->opt, res->img, res->obj, &err, &job->syms, nullptr, dstCache);
          if (compiledOk) {
            if (job->compiled)
              job->compiled(*job->M, res->obj, res->user.get());
            res->obj.ir = nullptr;
            for (auto& ex : res->exports)
              ex.ptr = res->img.lookup(res->obj, ex.name.c_str());
          } else {
            res.reset();
          }
        }
      }
      {
        std::lock_guard<std::mutex> lk(mu_);
        if (res) {
          doneQ_.push_back(std::move(res));
          hasReady.store(true, std::memory_order_release);
          completed.fetch_add(1, std::memory_order_relaxed);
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
