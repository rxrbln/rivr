// rivr - WebAssembly 2.0/3.0 + SIMD + Threads + EH + Memory64 runtime
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#include "wasm_gc.h"
#include "vm_jit.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <limits>
#include <unordered_map>

#if defined(__linux__) || defined(__unix__) || defined(__APPLE__)
#include <sys/mman.h>
#define RIVR_WASM_HAS_MMAP 1
#define WASM_SETJMP(env) _setjmp(env)
#define WASM_LONGJMP(env, val) _longjmp(env, val)
#else
#define WASM_SETJMP(env) setjmp(env)
#define WASM_LONGJMP(env, val) longjmp(env, val)
#endif

#if defined(__linux__) && UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFULL
#include <csignal>
#define RIVR_WASM_HAS_GUARD_MEM 1
#endif

namespace rivr_wasm {

// ============================================================================
// Traps
// ============================================================================

const char* trapMessage(int32_t code) {
  switch (code) {
  case TRAP_NONE: return "wasm trap: none";
  case TRAP_UNREACHABLE: return "wasm trap: unreachable";
  case TRAP_DIV_ZERO: return "wasm trap: integer divide by zero";
  case TRAP_INT_OVERFLOW: return "wasm trap: integer overflow";
  case TRAP_INVALID_CONV: return "wasm trap: invalid conversion to integer";
  case TRAP_OOB_MEM: return "wasm trap: out of bounds memory access";
  case TRAP_UNDEF_ELEM: return "wasm trap: undefined element";
  case TRAP_INDIRECT_TYPE: return "wasm trap: indirect call type mismatch";
  case TRAP_HOST_ERROR: return "wasm trap: host function error";
  case TRAP_UNALIGNED_ATOMIC: return "wasm trap: unaligned atomic";
  case TRAP_OOB_TABLE: return "wasm trap: out of bounds table access";
  case TRAP_STACK_OVERFLOW: return "wasm trap: call stack exhausted";
  case TRAP_EXCEPTION: return "wasm trap: uncaught exception";
  case TRAP_NULL_REF: return "wasm trap: dereferencing a null reference";
  case TRAP_CAST: return "wasm trap: illegal cast";
  case TRAP_OOB_ARRAY: return "wasm trap: array element access out of bounds";
  case TRAP_ARRAY_SIZE: return "wasm trap: requested new array is too large";
  case TRAP_NO_MEMORY: return "wasm trap: no memory for an object";
  case TRAP_OOB_SEGMENT: return "wasm trap: access beyond the end of a segment";
  case TRAP_ENDED: return "wasm trap: ended by the host";
  case TRAP_OOB_STRING: return "wasm trap: access beyond the end of a string";
  case TRAP_COMPILE: return "wasm trap: the function could not be compiled";
  case TRAP_NULL_EXN: return "wasm trap: null exception reference";
  default: return "wasm trap";
  }
}

namespace {

// Of a call that returns when it ended in a trap
struct JumpFrame : TrapFrame {
  jmp_buf env;
};

inline void link(TrapFrame& frame, WasmCtx* ctx, TrapExit leave, void* host) {
  frame.prev = gCalls.trap;
  frame.exn = gCalls.exn;
  frame.activeCtx = ctx;
  frame.stack = reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
  frame.leave = leave;
  frame.host = host;
  gCalls.activation += !frame.prev;
  gCalls.trap = &frame;
  gCalls.exn = nullptr;
}

inline void unlink(const TrapFrame& frame) {
  gCalls.exn = frame.exn;
  gCalls.trap = frame.prev;
}

[[noreturn]] void leaveByTrap(TrapFrame* frame, int32_t code) {
  if (code != TRAP_EXCEPTION)
    frame->activeCtx->inst->takeException();  // one that nobody asked for
  if (!frame->leave)
    WASM_LONGJMP(static_cast<JumpFrame*>(frame)->env, code ? code : 1);
  WasmCtx* const ctx = frame->activeCtx;
  unlink(*frame);
  frame->leave(frame->host, ctx->inst, code);
  std::abort();
}

#ifdef RIVR_WASM_HAS_GUARD_MEM
// Read by other threads and the handler of the signal at any time: between two uses `base` is beyond every address
struct GuardRegion {
  std::atomic<uintptr_t> base{UINTPTR_MAX};
  std::atomic<uintptr_t> end{0};
  std::atomic<bool> active{true};
  GuardRegion* next = nullptr;
};

std::atomic<GuardRegion*> gGuardRegions{nullptr};
std::once_flag gSigsegvOnce;
struct sigaction gPrevSigsegv{};

void registerGuardRegion(uintptr_t base, size_t len) {
  // Reuse an inactive slot if available so repeated Memory create/destroy stays O(live).
  for (GuardRegion* r = gGuardRegions.load(std::memory_order_acquire); r; r = r->next) {
    bool expected = false;
    if (!r->active.load(std::memory_order_relaxed) && r->active.compare_exchange_strong(expected, true)) {
      r->base = base;
      r->end = base + len;
      return;
    }
  }
  auto* r = new GuardRegion{base, base + len, true, nullptr};
  GuardRegion* head = gGuardRegions.load(std::memory_order_relaxed);
  do {
    r->next = head;
  } while (!gGuardRegions.compare_exchange_weak(head, r, std::memory_order_release, std::memory_order_relaxed));
}

void unregisterGuardRegion(uintptr_t base) {
  for (GuardRegion* r = gGuardRegions.load(std::memory_order_acquire); r; r = r->next) {
    if (r->active.load(std::memory_order_relaxed) && r->base == base) {
      r->base = UINTPTR_MAX;
      r->end = 0;
      r->active.store(false, std::memory_order_release);
      return;
    }
  }
}

void wasmSigsegvHandler(int sig, siginfo_t* si, void* uctx) {
  (void)uctx;
  TrapFrame* tf = gCalls.trap;
  if (tf && tf->activeCtx && si) {
    uintptr_t fault = reinterpret_cast<uintptr_t>(si->si_addr);
    for (GuardRegion* r = gGuardRegions.load(std::memory_order_acquire); r; r = r->next)
      if (r->active.load(std::memory_order_relaxed) && fault >= r->base && fault < r->end) {
        leaveByTrap(tf, TRAP_OOB_MEM);
      }
  }
  sigaction(SIGSEGV, &gPrevSigsegv, nullptr);
  raise(sig);
}

void ensureSigsegvHandler() {
  std::call_once(gSigsegvOnce, [] {
    struct sigaction sa{};
    sa.sa_sigaction = wasmSigsegvHandler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_SIGINFO | SA_NODEFER;
    sigaction(SIGSEGV, &sa, &gPrevSigsegv);
  });
}
#endif

}  // namespace

// Helper for reading extended constant expressions in Instance::evalConstExpr.
struct ConstReader {
  const uint8_t* p;
  size_t n;
  size_t pos = 0;
  bool sawExn = false;

  bool eof() const { return pos >= n; }
  bool readByte(uint8_t& out) {
    if (pos >= n)
      return false;
    out = p[pos++];
    return true;
  }
  bool readBytes(void* dst, size_t len) {
    if (len > n - pos)
      return false;
    std::memcpy(dst, p + pos, len);
    pos += len;
    return true;
  }
  bool readU32(uint32_t& out) {
    uint32_t r = 0;
    unsigned shift = 0;
    for (int i = 0; i < 5; i++) {
      uint8_t b = 0;
      if (!readByte(b))
        return false;
      r |= (uint32_t)(b & 0x7Fu) << shift;
      if ((b & 0x80u) == 0) {
        out = r;
        return true;
      }
      shift += 7;
    }
    return false;
  }
  bool readI32(int32_t& out) {
    uint32_t r = 0;
    unsigned shift = 0;
    uint8_t b = 0;
    for (int i = 0; i < 5; i++) {
      if (!readByte(b))
        return false;
      r |= (uint32_t)(b & 0x7Fu) << shift;
      shift += 7;
      if ((b & 0x80u) == 0) {
        if (shift < 32 && (b & 0x40u))
          r |= (~0u << shift);
        out = (int32_t)r;
        return true;
      }
    }
    return false;
  }
  bool readS33(int64_t& out) { return readI64(out); }
  bool readI64(int64_t& out) {
    uint64_t r = 0;
    unsigned shift = 0;
    uint8_t b = 0;
    for (int i = 0; i < 10; i++) {
      if (!readByte(b))
        return false;
      r |= (uint64_t)(b & 0x7Fu) << shift;
      shift += 7;
      if ((b & 0x80u) == 0) {
        if (shift < 64 && (b & 0x40u))
          r |= (~0ull << shift);
        out = (int64_t)r;
        return true;
      }
    }
    return false;
  }
};

namespace {

}  // namespace

uintptr_t outermostCall() {
  const TrapFrame* frame = gCalls.trap;
  while (frame && frame->prev)
    frame = frame->prev;
  return frame ? frame->stack : 0;
}

CallState& callState() { return gCalls; }

bool hasHandler() { return gCalls.exn != nullptr; }

// ============================================================================
// Memory (unshared growable + shared fixed-base atomic with wait/notify)
// ============================================================================

struct Memory::WaitState {
  struct Waiter {
    std::condition_variable cv;
    bool notified = false;
  };
  std::mutex mu;
  std::unordered_map<uint64_t, std::deque<Waiter*>> queues;
};

Memory::Memory() = default;

Memory::~Memory() {
#ifdef RIVR_WASM_HAS_GUARD_MEM
  if (_guarded && _base)
    unregisterGuardRegion(reinterpret_cast<uintptr_t>(_base));
#endif
  if (_base) {
#ifdef RIVR_WASM_HAS_MMAP
    if (_reservedBytes > 0)
      munmap(_base, _reservedBytes);
    else
      std::free(_base);
#else
    std::free(_base);
#endif
    _base = nullptr;
    _reservedBytes = 0;
    _guarded = false;
  }
}

bool Memory::init(uint64_t initialPages, uint64_t maxPages, bool hasMax, bool shared, bool is64) {
  std::lock_guard<std::mutex> lk(_mu);
#ifdef RIVR_WASM_HAS_GUARD_MEM
  if (_guarded && _base)
    unregisterGuardRegion(reinterpret_cast<uintptr_t>(_base));
#endif
  if (_base) {
#ifdef RIVR_WASM_HAS_MMAP
    if (_reservedBytes > 0)
      munmap(_base, _reservedBytes);
    else
      std::free(_base);
#else
    std::free(_base);
#endif
    _base = nullptr;
    _reservedBytes = 0;
    _guarded = false;
  }

  uint64_t cap = is64 ? MAX_PAGES_64 : MAX_PAGES;
  uint64_t effMax = hasMax ? maxPages : cap;
  if (initialPages > std::min(cap, _pageLimit) || initialPages > effMax)
    return false;
  if (shared && !hasMax)
    return false;
  if constexpr (sizeof(size_t) < 8) {
    uint64_t maxHostPages = (uint64_t)(std::numeric_limits<size_t>::max() / PAGE_SIZE);
    if (initialPages > maxHostPages || (shared && effMax > maxHostPages))
      return false;
  }

  _maxPages = effMax;
  _hasMax = hasMax;
  _shared = shared;
  _is64 = is64;
  _guarded = false;

  if (shared)
    _waiters = std::make_unique<WaitState>();
  else
    _waiters.reset();

#ifdef RIVR_WASM_HAS_GUARD_MEM
  if (!is64) {
    void* p = mmap(nullptr, GUARD_RESERVE, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p != MAP_FAILED) {
      if (initialPages > 0 && mprotect(p, (size_t)initialPages * PAGE_SIZE, PROT_READ | PROT_WRITE) != 0) {
        munmap(p, GUARD_RESERVE);
        return false;
      }
      _base = static_cast<uint8_t*>(p);
      _reservedBytes = GUARD_RESERVE;
      _guarded = true;
      ensureSigsegvHandler();
      registerGuardRegion(reinterpret_cast<uintptr_t>(_base), GUARD_RESERVE);
      _pages.store(initialPages, std::memory_order_release);
      return true;
    }
  }
#endif

  if (shared) {
    size_t reserveBytes = (size_t)std::min({effMax, cap, _pageLimit}) * PAGE_SIZE;
    if (reserveBytes > 0) {
#ifdef RIVR_WASM_HAS_MMAP
      void* p = mmap(nullptr, reserveBytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
      if (p == MAP_FAILED)
        return false;
      _base = static_cast<uint8_t*>(p);
#else
      _base = static_cast<uint8_t*>(std::calloc(1, reserveBytes));
      if (!_base)
        return false;
#endif
      _reservedBytes = reserveBytes;
    }
    _pages.store(initialPages, std::memory_order_release);
  } else {
    if (initialPages > 0) {
      _base = static_cast<uint8_t*>(std::calloc((size_t)initialPages, PAGE_SIZE));
      if (!_base)
        return false;
    }
    _pages.store(initialPages, std::memory_order_release);
  }
  return true;
}

int64_t Memory::grow(uint64_t delta) {
  std::vector<GrowCallback> cbs;
  uint8_t* newBase = nullptr;
  size_t newBytes = 0;
  uint64_t prevPages = 0;
  bool shared = false;

  {
    std::lock_guard<std::mutex> lk(_mu);
    const uint64_t cap = std::min<uint64_t>({_maxPages, _pageLimit, _is64 ? MAX_PAGES_64 : MAX_PAGES});
    prevPages = _pages.load(std::memory_order_relaxed);
    if (delta > cap || prevPages > cap - delta)
      return -1;

    uint64_t nextPages = prevPages + delta;
    if constexpr (sizeof(size_t) < 8) {
      if (nextPages > (uint64_t)(std::numeric_limits<size_t>::max() / PAGE_SIZE))
        return -1;
    }
    newBytes = (size_t)nextPages * PAGE_SIZE;
    if (!delta) {
      // The storage stays, but the script gets a new buffer
    } else if (_guarded) {
#ifdef RIVR_WASM_HAS_GUARD_MEM
      if (mprotect(_base + (size_t)prevPages * PAGE_SIZE, (size_t)delta * PAGE_SIZE, PROT_READ | PROT_WRITE) != 0)
        return -1;
      _pages.store(nextPages, std::memory_order_release);
#else
      return -1;
#endif
    } else if (_shared) {
      // Shared memory reserves maxPages upfront so _base never relocates.
      _pages.store(nextPages, std::memory_order_release);
    } else {
      uint8_t* p = static_cast<uint8_t*>(std::realloc(_base, newBytes));
      if (!p)
        return -1;
      std::memset(p + (size_t)prevPages * PAGE_SIZE, 0, (size_t)delta * PAGE_SIZE);
      _base = p;
      _pages.store(nextPages, std::memory_order_release);
    }
    newBase = _base;
    shared = _shared;
    for (Instance* user : _users)
      user->placeMemory(*this, newBytes);
    cbs = _callbacks;
  }

  for (const auto& cb : cbs)
    if (cb)
      cb(newBase, newBytes, shared);
  return (int64_t)prevPages;
}

void Memory::attach(Instance* user) {
  std::lock_guard<std::mutex> lk(_mu);
  _users.insert(user);
  user->placeMemory(*this, byteSize());
}

void Memory::detach(Instance* user) {
  std::lock_guard<std::mutex> lk(_mu);
  _users.erase(user);
}

void Memory::addGrowCallback(GrowCallback cb) {
  std::lock_guard<std::mutex> lk(_mu);
  _callbacks.push_back(std::move(cb));
}

namespace {
struct GlobalAtomicsWaiter {
  struct Waiter {
    std::condition_variable cv;
    bool notified = false;
  };
  struct Entry {
    Waiter* sync = nullptr;
    std::shared_ptr<AsyncAtomicWait> async;
  };
  std::mutex mu;
  std::unordered_map<const void*, std::deque<Entry>> queues;
};
GlobalAtomicsWaiter& globalAtomics() {
  static GlobalAtomicsWaiter table;
  return table;
}
thread_local void (*gAtomicWaitObserver)(bool, void*) = nullptr;
thread_local void* gAtomicWaitObserverData = nullptr;

struct AtomicWaitScope {
  bool active = false;
  AtomicWaitScope() {
    if (gAtomicWaitObserver) {
      active = true;
      gAtomicWaitObserver(true, gAtomicWaitObserverData);
    }
  }
  ~AtomicWaitScope() {
    if (active && gAtomicWaitObserver)
      gAtomicWaitObserver(false, gAtomicWaitObserverData);
  }
};

template <typename T, typename LoadFn>
int32_t globalAtomicWaitImpl(const void* addr, T expected, int64_t timeoutNs, LoadFn&& loadVal,
                             bool (*shouldStop)(void*), void* stopData) {
  if (!addr)
    return -1;
  auto& g = globalAtomics();
  std::unique_lock<std::mutex> lk(g.mu);
  if (loadVal(addr) != expected)
    return 1;
  if (timeoutNs == 0)
    return 2;

  AtomicWaitScope waitScope;
  GlobalAtomicsWaiter::Waiter w;
  g.queues[addr].push_back(GlobalAtomicsWaiter::Entry{&w, nullptr});

  auto removeWaiter = [&]() {
    auto it = g.queues.find(addr);
    if (it != g.queues.end()) {
      auto& dq = it->second;
      for (auto dit = dq.begin(); dit != dq.end(); ++dit) {
        if (dit->sync == &w) {
          dq.erase(dit);
          break;
        }
      }
      if (dq.empty())
        g.queues.erase(it);
    }
  };

  const bool hasDeadline = timeoutNs > 0;
  const auto deadline = hasDeadline
      ? std::chrono::steady_clock::now() + std::chrono::nanoseconds(timeoutNs)
      : std::chrono::steady_clock::time_point{};
  constexpr auto kPollSlice = std::chrono::milliseconds(20);

  for (;;) {
    if (shouldStop && shouldStop(stopData)) {
      removeWaiter();
      return -2;
    }
    if (!hasDeadline) {
      if (shouldStop) {
        if (w.cv.wait_for(lk, kPollSlice, [&] { return w.notified; }))
          return 0;
      } else {
        w.cv.wait(lk, [&] { return w.notified; });
        return 0;
      }
    } else {
      const auto now = std::chrono::steady_clock::now();
      if (now >= deadline) {
        removeWaiter();
        return 2;
      }
      const auto rem = deadline - now;
      const auto slice = (shouldStop && rem > kPollSlice) ? kPollSlice : rem;
      if (w.cv.wait_for(lk, slice, [&] { return w.notified; }))
        return 0;
    }
  }
}

template <typename T, typename LoadFn>
std::shared_ptr<AsyncAtomicWait> globalAtomicWaitAsyncImpl(const void* addr, T expected, LoadFn&& loadVal,
                                                           std::function<void()> wakeup) {
  if (!addr)
    return nullptr;
  auto& g = globalAtomics();
  std::lock_guard<std::mutex> lk(g.mu);
  if (loadVal(addr) != expected)
    return nullptr;
  auto tok = std::make_shared<AsyncAtomicWait>();
  tok->wakeup = std::move(wakeup);
  g.queues[addr].push_back(GlobalAtomicsWaiter::Entry{nullptr, tok});
  return tok;
}
}  // namespace

int32_t globalAtomicWait32(const void* addr, int32_t expected, int64_t timeoutNs,
                           bool (*shouldStop)(void*), void* stopData) {
  return globalAtomicWaitImpl(addr, expected, timeoutNs, [](const void* p) -> int32_t {
    return (int32_t)leToHost32(__atomic_load_n(reinterpret_cast<const uint32_t*>(p), __ATOMIC_SEQ_CST));
  }, shouldStop, stopData);
}

int32_t globalAtomicWait64(const void* addr, int64_t expected, int64_t timeoutNs,
                           bool (*shouldStop)(void*), void* stopData) {
  return globalAtomicWaitImpl(addr, expected, timeoutNs, [](const void* p) -> int64_t {
    return (int64_t)leToHost64(__atomic_load_n(reinterpret_cast<const uint64_t*>(p), __ATOMIC_SEQ_CST));
  }, shouldStop, stopData);
}

std::shared_ptr<AsyncAtomicWait> globalAtomicWaitAsync32(const void* addr, int32_t expected,
                                                         std::function<void()> wakeup) {
  return globalAtomicWaitAsyncImpl(addr, expected, [](const void* p) -> int32_t {
    return (int32_t)leToHost32(__atomic_load_n(reinterpret_cast<const uint32_t*>(p), __ATOMIC_SEQ_CST));
  }, std::move(wakeup));
}

std::shared_ptr<AsyncAtomicWait> globalAtomicWaitAsync64(const void* addr, int64_t expected,
                                                         std::function<void()> wakeup) {
  return globalAtomicWaitAsyncImpl(addr, expected, [](const void* p) -> int64_t {
    return (int64_t)leToHost64(__atomic_load_n(reinterpret_cast<const uint64_t*>(p), __ATOMIC_SEQ_CST));
  }, std::move(wakeup));
}

void globalAtomicCancelAsync(const void* addr, const std::shared_ptr<AsyncAtomicWait>& token) {
  if (!token)
    return;
  token->cancelled.store(true, std::memory_order_release);
  if (!addr)
    return;
  auto& g = globalAtomics();
  std::lock_guard<std::mutex> lk(g.mu);
  auto it = g.queues.find(addr);
  if (it == g.queues.end())
    return;
  auto& dq = it->second;
  for (auto dit = dq.begin(); dit != dq.end(); ++dit) {
    if (dit->async == token) {
      dq.erase(dit);
      break;
    }
  }
  if (dq.empty())
    g.queues.erase(it);
}

uint32_t globalAtomicNotify(const void* addr, uint32_t count) {
  if (!addr || count == 0)
    return 0;
  std::vector<std::function<void()>> wakeups;
  uint32_t woken = 0;
  {
    auto& g = globalAtomics();
    std::lock_guard<std::mutex> lk(g.mu);
    auto it = g.queues.find(addr);
    if (it == g.queues.end())
      return 0;
    auto& dq = it->second;
    while (woken < count && !dq.empty()) {
      auto e = std::move(dq.front());
      dq.pop_front();
      if (e.sync) {
        e.sync->notified = true;
        e.sync->cv.notify_one();
        woken++;
      } else if (e.async) {
        if (!e.async->cancelled.load(std::memory_order_acquire) &&
            !e.async->notified.exchange(true, std::memory_order_acq_rel)) {
          if (e.async->wakeup)
            wakeups.push_back(e.async->wakeup);
          woken++;
        }
      }
    }
    if (dq.empty())
      g.queues.erase(it);
  }
  for (const auto& cb : wakeups)
    cb();
  return woken;
}

void setAtomicWaitObserver(void (*fn)(bool waiting, void* data), void* data) {
  gAtomicWaitObserver = fn;
  gAtomicWaitObserverData = data;
}

int32_t Memory::atomicWait32(uint64_t addr, int32_t expected, int64_t timeoutNs,
                             bool (*shouldStop)(void*), void* stopData) {
  if (!_shared || !_base || addr > byteSize() || byteSize() - addr < 4)
    return -1;
  return globalAtomicWait32(_base + (size_t)addr, expected, timeoutNs, shouldStop, stopData);
}

int32_t Memory::atomicWait64(uint64_t addr, int64_t expected, int64_t timeoutNs,
                             bool (*shouldStop)(void*), void* stopData) {
  if (!_shared || !_base || addr > byteSize() || byteSize() - addr < 8)
    return -1;
  return globalAtomicWait64(_base + (size_t)addr, expected, timeoutNs, shouldStop, stopData);
}

uint32_t Memory::atomicNotify(uint64_t addr, uint32_t count) {
  if (!_shared || !_base || count == 0 || addr > byteSize() || byteSize() - addr < 4)
    return 0;
  return globalAtomicNotify(_base + (size_t)addr, count);
}

// ============================================================================
// Table
// ============================================================================

void Table::attach(Instance* user) {
  _users.insert(user);
  user->placeTable(*this);
}

static const char* limitsMismatch(const Limits& wanted, uint64_t size, bool hasMax, uint64_t max, bool is64) {
  if (is64 != wanted.is64)
    return "address type mismatch";
  if (size < wanted.min)
    return "too small";
  if (wanted.hasMax && (!hasMax || max > wanted.max))
    return "maximum size mismatch";
  return nullptr;
}

const char* Memory::mismatch(const Limits& wanted) const {
  if (_shared != wanted.shared)
    return "shared flag mismatch";
  return limitsMismatch(wanted, pages(), _hasMax, maxPages(), _is64);
}

const char* Table::mismatch(ValType wantedElem, const Limits& wanted) const {
  if (_elemType != wantedElem)
    return "element type mismatch";
  return limitsMismatch(wanted, size(), _hasMax, _max, _is64);
}

int32_t Table::grow(uint32_t delta, const TableEntry& init) {
  uint32_t cur = (uint32_t)_entries.size();
  if (delta == 0)
    return (int32_t)cur;
  if (_hasMax && (delta > _max || cur > _max - delta))
    return -1;
  if (delta > MAX_SIZE || cur > MAX_SIZE - delta)
    return -1;
  _entries.resize((size_t)cur + delta, init);
  for (Instance* user : _users)
    user->placeTable(*this);
  return (int32_t)cur;
}

bool Table::get(uint32_t idx, TableEntry& out) const {
  if (idx >= _entries.size())
    return false;
  out = _entries[idx];
  return true;
}

bool Table::set(uint32_t idx, const TableEntry& val) {
  if (idx >= _entries.size())
    return false;
  _entries[idx] = val;
  return true;
}

bool Table::fill(uint32_t d, const TableEntry& val, uint32_t n) {
  if ((uint64_t)d + n > _entries.size())
    return false;
  for (uint32_t i = 0; i < n; i++)
    _entries[d + i] = val;
  return true;
}

bool Table::copyFrom(const Table& src, uint32_t d, uint32_t s, uint32_t n) {
  if ((uint64_t)d + n > _entries.size() || (uint64_t)s + n > src._entries.size())
    return false;
  if (n == 0)
    return true;
  if (&src == this && d > s && d < s + n)
    for (uint32_t i = n; i-- > 0;)
      _entries[d + i] = _entries[s + i];
  else
    for (uint32_t i = 0; i < n; i++)
      _entries[d + i] = src._entries[s + i];
  return true;
}

// ============================================================================
// Global
// ============================================================================

Val Global::getVal() const {
  if (type == ValType::V128) {
    Val v;
    v.type = type;
    std::memcpy(v.v128.u8, storage, 16);
    return v;
  }
  return Val::fromRawSlot(type, storage[0]);
}

void Global::setVal(const Val& v) {
  if (type == ValType::V128) {
    std::memcpy(storage, &v.v128, 16);
  } else {
    storage[0] = v.toRawSlot();
    storage[1] = 0;
  }
}

// ============================================================================
// Instance
// ============================================================================

uint64_t Instance::funcRef(uint32_t funcIdx) {
  if (funcIdx >= _funcCells.size())
    return REF_NULL;
  FuncCell& cell = _funcCells[funcIdx];
  if (cell.ownerCtx != &_ctx)
    return cell.rawRef;
  if (!cell.jitFn)
    cell.jitFn = _compiled->callable(funcIdx);
  return cellRef(&cell);
}

bool Instance::isA(const FuncCell& func, uint32_t typeIdx) const {
  const auto* ctx = static_cast<const WasmCtx*>(func.ownerCtx);
  return typeIdx < _mod->rtts.size() && ctx->inst->funcRtt(func.func)->isA(_mod->rtts[typeIdx]);
}

// Makes what references to the functions name. Those that the code of the module refers to have a stub already
void Instance::linkFunctions() {
  _funcCells.resize(_compiled->stubFns.size());
  for (uint32_t i = 0; i < _funcCells.size(); i++) {
    FuncCell& cell = _funcCells[i];
    cell.jitFn = _compiled->stubFns[i];
    cell.rawRef = cellRef(&cell);
    cell.canonType = _compiled->fnCanonTypes[i];
    cell.func = i;
    cell.ownerCtx = &_ctx;
  }
  _ctx.funcCells = _funcCells.data();
}

std::shared_ptr<CompiledModule> Module::compiled(const CodeOptions& options, std::string& err) {
  static thread_local const std::shared_ptr<void> self = std::make_shared<char>();
  const std::lock_guard<std::mutex> hold(_codes->lock);
  for (ThreadCode& c : _codes->list) {
    if (!(c.options == options))
      continue;
    const bool isFree = c.thread.expired() && c.code.use_count() == 1;
    if (!isFree && c.thread.lock() != self)
      continue;
    std::atomic_thread_fence(std::memory_order_acquire);
    c.thread = self;
    return c.code;
  }
  auto code = std::make_shared<CompiledModule>();
  if (!code->begin(*this, options, err))
    return nullptr;
  _codes->list.push_back({self, options, code});
  return code;
}

void Instance::leaveCode() {
  if (_compiled)
    _compiled->users.erase(std::remove(_compiled->users.begin(), _compiled->users.end(), this), _compiled->users.end());
  _compiled.reset();
}

void* Instance::codeOf(uint32_t funcIdx, std::string& err) {
  if (!_compiled || funcIdx >= _compiled->funcTypeIds.size()) {
    err = "invalid wasm function index";
    return nullptr;
  }
  takeCode();
  void* const had = _compiled->codeFns[funcIdx];
  if (!_compiled->isWanted(funcIdx))
    return had;
  const double from = vmNowMs();
  void* fn = _compiled->code(funcIdx, _helpers, err);
  if (fn != had)
    placeCode(funcIdx);
  if (compiled)
    compiled(vmNowMs() - from);
  return fn;
}

// Tells the instances of this code about the new one of a function
void Instance::placeCode(uint32_t funcIdx) {
  const size_t imported = _mod->numImportedFuncs;
  const size_t work = 64 + (funcIdx < imported ? 0 : _mod->funcs[funcIdx - imported].code.size());
  for (Instance* user : _compiled->users) {
    if (funcIdx < user->_funcCells.size() && user->_funcCells[funcIdx].jitFn && user->_funcCells[funcIdx].ownerCtx == &user->_ctx)
      user->_funcCells[funcIdx].jitFn = _compiled->stubFns[funcIdx];
    user->_stubWork += work;
    user->replaceStubs();
  }
}

void Instance::takeCode() {
  if (__builtin_expect(_compiled && _compiled->hasReady->load(std::memory_order_relaxed), 0))
    for (uint32_t func : _compiled->takeReady())
      placeCode(func);
}

void* Instance::loopCode(uint32_t funcIdx, uint32_t loop) {
  takeCode();
  const double from = vmNowMs();
  std::string err;
  void* fn = _compiled->loopCode(funcIdx, loop, _helpers, err);
  if (compiled)
    compiled(vmNowMs() - from);
  return fn;
}

// Puts the code into the tables in place of the stubs, when as much was compiled as there is to search
void Instance::replaceStubs() {
  size_t entries = 0;
  for (const auto& t : _tables)
    entries += t && isFuncRef(t->elemType()) ? t->size() : 0;
  for (const auto& vals : _elemValues)
    entries += vals.size();
  if (_stubWork < entries / 16)
    return;
  _stubWork = 0;
  auto replace = [&](TableEntry& e) {
    if (e.ownerCtx == &_ctx && e.jitFn)
      e.jitFn = _compiled->stubFns[e.func];
  };
  for (const auto& t : _tables)
    if (t && isFuncRef(t->elemType()))
      std::for_each(t->data(), t->data() + t->size(), replace);
  for (auto& vals : _elemValues)
    std::for_each(vals.begin(), vals.end(), replace);
}

Instance::~Instance() {
  leaveCode();
  leaveViews();
  for (const auto& ex : _exnArena)
    if (ex->holder == this)
      ex->holder = nullptr;
  if (_heap)
    _heap->instances.erase(std::remove(_heap->instances.begin(), _heap->instances.end(), this), _heap->instances.end());
}

void Instance::markRoots(GcHeap& heap) const {
  auto markEntries = [&](ValType type, const TableEntry* entries, size_t n) {
    if (isFuncRef(type))
      return;  // these keep instances, not objects
    for (size_t i = 0; i < n; i++)
      heap.mark(type, entries[i].rawRef);
  };
  for (const auto& g : _globals)
    if (g && isRefType(g->type))
      heap.mark(g->type, g->storage[0]);
  for (const auto& t : _tables)
    if (t)
      markEntries(t->elemType(), t->data(), t->size());
  for (size_t i = 0; i < _elemValues.size(); i++)
    markEntries(_mod->elems[i].elemType, _elemValues[i].data(), _elemValues[i].size());
  for (const auto& ex : _exnArena)
    for (const Val& v : ex->payload)
      if (isRefType(v.type))
        heap.mark(v.type, v.u.raw);
  for (const std::vector<uint64_t>* buf : {&_argBuf, &_retBuf})
    for (uint64_t word : *buf)
      heap.markWord(word);
}

// Data of a module is little endian
static void copyElements(uint8_t* dst, const uint8_t* src, size_t n, uint32_t size) {
  if (!kHostBigEndian || size == 1) {
    std::memcpy(dst, src, n * size);
    return;
  }
  for (size_t i = 0; i < n; i++)
    std::reverse_copy(src + i * size, src + (i + 1) * size, dst + i * size);
}

static GcObject* arrayAt(WasmCtx* ctx, uint64_t ref, uint32_t at, uint32_t n) {
  if (ref == REF_NULL)
    rivr_wasm_trap(ctx, TRAP_NULL_REF);
  GcObject* o = gcObject(ref);
  if ((uint64_t)at + n > o->length)
    rivr_wasm_trap(ctx, TRAP_OOB_ARRAY);
  return o;
}

// Called about every two milliseconds: the number of rounds follows the time that the last ones took
int32_t Instance::pollHost() {
  static constexpr double kEveryMs = 2;
  static constexpr int32_t kMin = 16, kMax = 1 << 24;
  const double now = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
  const double took = std::max(now - _polledAt, 1e-3);
  _polledAt = now;
  // not more at once, as the time may have gone elsewhere or the next loop may do more
  const double rounds = _pollRounds * std::clamp(kEveryMs / took, 0.125, 2.0);
  _pollRounds = (int32_t)std::clamp(rounds, (double)kMin, (double)kMax);
  takeCode();
  if (_poll && _poll())
    rivr_wasm_trap(&_ctx, TRAP_ENDED);
  return _ctx.rounds = _pollRounds;
}

int32_t rivr_wasm_poll(WasmCtx* ctx, int32_t) { return ctx->inst->pollHost(); }

bool isRefOf(uint64_t ref, ValType type) {
  if (ref == REF_NULL)
    return isNullable(type);
  const RefKind kind = refKind(type);
  if (isI31(ref) || isHostRef(ref))
    return kind == RefKind::Top || (isI31(ref) && (kind == RefKind::Eq || kind == RefKind::I31));
  return isSubtype(refTo(gcObject(ref)->rtt, false), type);
}

uint64_t Instance::arrayOf(const Rtt* rtt, uint32_t length) {
  GcObject* o = _heap->newArray(rtt, length);
  if (!o)
    rivr_wasm_trap(&_ctx, TRAP_ARRAY_SIZE);
  return gcRef(o);
}

void Instance::arrayCopy(uint64_t dst, uint32_t dstAt, uint64_t src, uint32_t srcAt, uint32_t n) {
  GcObject* to = arrayAt(&_ctx, dst, dstAt, n);
  GcObject* from = arrayAt(&_ctx, src, srcAt, n);
  const size_t size = to->rtt->size;
  std::memmove(to->data() + dstAt * size, from->data() + srcAt * size, n * size);
}

void Instance::arrayFill(uint64_t dst, uint32_t at, const void* value, uint32_t n) {
  GcObject* o = arrayAt(&_ctx, dst, at, n);
  const size_t size = o->rtt->size;
  uint8_t* p = o->data() + at * size;
  switch (size) {
  case 1: std::memset(p, *static_cast<const uint8_t*>(value), n); break;
  case 2: std::fill_n(reinterpret_cast<uint16_t*>(p), n, *static_cast<const uint16_t*>(value)); break;
  case 4: std::fill_n(reinterpret_cast<uint32_t*>(p), n, *static_cast<const uint32_t*>(value)); break;
  case 8: std::fill_n(reinterpret_cast<uint64_t*>(p), n, *static_cast<const uint64_t*>(value)); break;
  default:
    for (uint32_t i = 0; i < n; i++)
      std::memcpy(p + i * size, value, size);
  }
}

void Instance::arrayInitData(uint64_t dst, uint32_t at, uint32_t dataIdx, uint32_t from, uint32_t n) {
  GcObject* o = arrayAt(&_ctx, dst, at, n);
  const size_t size = o->rtt->size;
  const size_t have = _dataDropped[dataIdx] ? 0 : _mod->datas[dataIdx].bytes.size();
  if (from > have || (have - from) / size < n)
    rivr_wasm_trap(&_ctx, TRAP_OOB_SEGMENT);
  copyElements(o->data() + at * size, _mod->datas[dataIdx].bytes.data() + from, n, (uint32_t)size);
}

void Instance::arrayInitElem(uint64_t dst, uint32_t at, uint32_t elemIdx, uint32_t from, uint32_t n) {
  GcObject* o = arrayAt(&_ctx, dst, at, n);
  const std::vector<TableEntry>& vals = _elemValues[elemIdx];
  if ((uint64_t)from + n > (_elemDropped[elemIdx] ? 0 : vals.size()))
    rivr_wasm_trap(&_ctx, TRAP_OOB_SEGMENT);
  for (uint32_t i = 0; i < n; i++)
    reinterpret_cast<uint64_t*>(o->data())[at + i] = vals[from + i].rawRef;
}

uint64_t Instance::arrayNewSeg(uint32_t typeIdx, uint32_t segIdx, uint32_t from, uint32_t n) {
  const Rtt* rtt = _mod->rtts[typeIdx];
  const bool isElem = isRefType(rtt->fields[0].type);
  const size_t have = isElem ? (_elemDropped[segIdx] ? 0 : _elemValues[segIdx].size())
                             : (_dataDropped[segIdx] ? 0 : _mod->datas[segIdx].bytes.size());
  if (from > have || (have - from) / (isElem ? 1 : rtt->size) < n)  // before there is an array for it
    rivr_wasm_trap(&_ctx, TRAP_OOB_SEGMENT);
  const uint64_t ref = arrayOf(rtt, n);
  if (isElem)
    arrayInitElem(ref, 0, segIdx, from, n);
  else
    arrayInitData(ref, 0, segIdx, from, n);
  return ref;
}

void* rivr_wasm_struct_new(WasmCtx* ctx, const Rtt* rtt) {
  GcObject* o = ctx->heap->newStruct(rtt);
  if (!o)
    rivr_wasm_trap(ctx, TRAP_NO_MEMORY);
  return o;
}
uint64_t rivr_wasm_array_new(WasmCtx* ctx, uint32_t typeIdx, uint32_t n) { return ctx->inst->arrayNew(typeIdx, n); }
uint64_t rivr_wasm_array_new_seg(WasmCtx* ctx, uint32_t typeIdx, uint32_t segIdx, uint32_t from, uint32_t n) {
  return ctx->inst->arrayNewSeg(typeIdx, segIdx, from, n);
}
void rivr_wasm_array_copy(WasmCtx* ctx, uint64_t dst, uint32_t dstAt, uint64_t src, uint32_t srcAt, uint32_t n) {
  ctx->inst->arrayCopy(dst, dstAt, src, srcAt, n);
}
void rivr_wasm_array_fill(WasmCtx* ctx, uint64_t dst, uint32_t at, const void* value, uint32_t n) {
  ctx->inst->arrayFill(dst, at, value, n);
}
void rivr_wasm_array_init_data(WasmCtx* ctx, uint64_t dst, uint32_t at, uint32_t dataIdx, uint32_t from, uint32_t n) {
  ctx->inst->arrayInitData(dst, at, dataIdx, from, n);
}
void rivr_wasm_array_init_elem(WasmCtx* ctx, uint64_t dst, uint32_t at, uint32_t elemIdx, uint32_t from, uint32_t n) {
  ctx->inst->arrayInitElem(dst, at, elemIdx, from, n);
}

void* rivr_wasm_loop_code(WasmCtx* ctx, uint32_t func, uint32_t loop) { return ctx->inst->loopCode(func, loop); }

uintptr_t rivr_wasm_is_subtype(uint32_t sub, uint32_t super) { return rttOf(sub)->isA(rttOf(super)); }

void* rivr_wasm_first_call(WasmCtx* ctx) {
  void* fn = ctx->inst->firstCall();
  if (!fn)
    rivr_wasm_trap(ctx, TRAP_COMPILE);
  return fn;
}

// Makes an object of a constant expression. They stay in `held` until the instance has them
bool Instance::evalGcConst(ConstReader& r, std::vector<Val>& st) {
  uint32_t op = 0, typeIdx = 0, n = 0;
  if (!r.readU32(op))
    return false;
  auto pop = [&] {
    Val v = st.back();
    st.pop_back();
    return v;
  };
  auto store = [](uint8_t* at, ValType t, const Val& v) {
    switch (t) {
    case ValType::I8: *at = (uint8_t)v.u.i32; break;
    case ValType::I16: *reinterpret_cast<uint16_t*>(at) = (uint16_t)v.u.i32; break;
    case ValType::I32: *reinterpret_cast<int32_t*>(at) = v.u.i32; break;
    case ValType::F32: *reinterpret_cast<uint32_t*>(at) = v.f32Bits(); break;
    case ValType::V128: std::memcpy(at, &v.v128, 16); break;
    default: *reinterpret_cast<uint64_t*>(at) = v.u.raw;
    }
  };
  if (op == 26 || op == 27) {  // any.convert_extern, extern.convert_any
    if (st.empty())
      return false;
    st.back().type = makeRef(op == 26 ? ValType::AnyRef : ValType::ExternRef, RefKind::Top, isNullable(st.back().type));
    return true;
  }
  if (op == 28) {  // ref.i31
    if (st.empty())
      return false;
    st.push_back(Val::fromRawSlot(makeRef(ValType::AnyRef, RefKind::I31, false), makeI31((uint32_t)pop().u.i32)));
    return true;
  }
  if (!r.readU32(typeIdx) || typeIdx >= _mod->rtts.size())
    return false;
  const Rtt* rtt = _mod->rtts[typeIdx];
  GcObject* o = nullptr;
  if (op == 0 || op == 1) {  // struct.new, struct.new_default
    if ((op == 0 && st.size() < rtt->fields.size()) || !(o = _heap->newStruct(rtt)))
      return false;
    std::memset(o->data(), 0, rtt->size - sizeof(GcObject));
    for (size_t i = rtt->fields.size(); op == 0 && i-- > 0;)
      store(reinterpret_cast<uint8_t*>(o) + rtt->fields[i].offset, rtt->fields[i].type, pop());
  } else if (op >= 6 && op <= 8) {  // array.new, array.new_default, array.new_fixed
    if (op == 8 ? !r.readU32(n) || st.size() < n : st.size() < 1 + size_t(op == 6))
      return false;
    if (op != 8)
      n = (uint32_t)pop().u.i32;
    if (!(o = _heap->newArray(rtt, n)))
      return false;
    const Val value = op == 6 ? pop() : Val{};
    for (uint32_t i = n; op != 7 && i-- > 0;)
      store(o->data() + size_t(i) * rtt->size, rtt->fields[0].type, op == 8 ? pop() : value);
  } else {
    return false;
  }
  _heap->held.push_back(gcRef(o));
  st.push_back(Val::fromRawSlot(refTo(rtt, false), gcRef(o)));
  return true;
}

bool Instance::evalConstExpr(const ConstExpr& expr, ValType expected, Val& out, std::string* err) {
  auto fail = [&](const char* msg) {
    if (err)
      *err = msg;
    return false;
  };
  ConstReader r{expr.code.data(), expr.code.size(), 0};
  std::vector<Val> st;
  while (!r.eof()) {
    uint8_t op = 0;
    if (!r.readByte(op))
      return fail("truncated const expr");
    if (op == 0x0B)
      break;
    switch (op) {
    case 0x41: {  // i32.const
      int32_t v = 0;
      if (!r.readI32(v))
        return fail("bad i32.const");
      st.push_back(Val::makeI32(v));
      break;
    }
    case 0x42: {  // i64.const
      int64_t v = 0;
      if (!r.readI64(v))
        return fail("bad i64.const");
      st.push_back(Val::makeI64(v));
      break;
    }
    case 0x43: {  // f32.const
      uint8_t b[4];
      if (!r.readBytes(b, 4))
        return fail("bad f32.const");
      st.push_back(Val::makeF32(readLeF32(b)));
      break;
    }
    case 0x44: {  // f64.const
      uint8_t b[8];
      if (!r.readBytes(b, 8))
        return fail("bad f64.const");
      st.push_back(Val::makeF64(readLeF64(b)));
      break;
    }
    case 0x23: {  // global.get
      uint32_t idx = 0;
      if (!r.readU32(idx) || idx >= _globals.size() || !_globals[idx])
        return fail("bad global.get in const expr");
      st.push_back(_globals[idx]->getVal());
      break;
    }
    case 0xD0: {  // ref.null
      ValType rt = ValType::FuncRef;
      if (!readHeapType(r, _mod->rtts, true, rt))
        return fail("bad ref.null in const expr");
      st.push_back(Val::zeroOf(rt));
      break;
    }
    case 0xD2: {  // ref.func
      uint32_t fidx = 0;
      if (!r.readU32(fidx))
        return fail("bad ref.func in const expr");
      st.push_back(Val::makeFuncRef(funcRef(fidx)));
      break;
    }
    case 0xFB: {
      if (!evalGcConst(r, st))
        return fail("bad object in const expr");
      break;
    }
    case 0x6A:
    case 0x6B:
    case 0x6C: {  // i32.add / sub / mul
      if (st.size() < 2)
        return fail("stack underflow in const expr");
      Val b = st.back();
      st.pop_back();
      Val a = st.back();
      st.pop_back();
      if (a.type != ValType::I32 || b.type != ValType::I32)
        return fail("type mismatch in i32 const expr");
      uint32_t ua = (uint32_t)a.u.i32, ub = (uint32_t)b.u.i32;
      uint32_t res = (op == 0x6A) ? (ua + ub) : (op == 0x6B) ? (ua - ub)
                                                             : (ua * ub);
      st.push_back(Val::makeI32((int32_t)res));
      break;
    }
    case 0x7C:
    case 0x7D:
    case 0x7E: {  // i64.add / sub / mul
      if (st.size() < 2)
        return fail("stack underflow in const expr");
      Val b = st.back();
      st.pop_back();
      Val a = st.back();
      st.pop_back();
      if (a.type != ValType::I64 || b.type != ValType::I64)
        return fail("type mismatch in i64 const expr");
      uint64_t ua = (uint64_t)a.u.i64, ub = (uint64_t)b.u.i64;
      uint64_t res = (op == 0x7C) ? (ua + ub) : (op == 0x7D) ? (ua - ub)
                                                             : (ua * ub);
      st.push_back(Val::makeI64((int64_t)res));
      break;
    }
    case 0xFD: {  // SIMD v128.const (subop 12)
      uint32_t sub = 0;
      if (!r.readU32(sub) || sub != 12)
        return fail("unsupported SIMD op in const expr");
      V128 v;
      if (!r.readBytes(v.u8, 16))
        return fail("truncated v128.const");
      st.push_back(Val::makeV128(v));
      break;
    }
    default: return fail("unsupported opcode in const expr");
    }
  }
  if (st.size() != 1)
    return fail("const expr did not produce a single value");
  if (st[0].type != expected && topOf(st[0].type) != topOf(expected))
    return fail("const expr type mismatch");
  out = st[0];
  out.type = expected;
  return true;
}

bool Instance::instantiate(std::shared_ptr<Module> mod, const HostImports& imports, std::string* outError,
                           bool verifyIR) {
  auto fail = [&](const std::string& msg) {
    if (outError)
      *outError = msg;
    return false;
  };
  if (!mod)
    return fail("null wasm module");

  leaveCode();
  leaveViews();
  _failure = Failure::Link;
  _mod = std::move(mod);
  if (!_heap) {
    static thread_local const std::shared_ptr<GcHeap> ofThread = std::make_shared<GcHeap>();
    _heap = imports.heap ? imports.heap : ofThread;
    _heap->instances.push_back(this);
  }
  struct Held {  // references of constant expressions, until globals and segments have them
    GcHeap& heap;
    size_t n = heap.held.size();
    ~Held() { heap.held.resize(n); }
  } held{*_heap};

  _mems.clear();
  _tables.clear();
  _globals.clear();
  _tags.clear();
  _globalPtrs.clear();
  _hostFuncs.clear();
  _fastHosts.clear();
  _dataDropped.clear();
  _elemDropped.clear();
  _elemValues.clear();
  _exnArena.clear();
  _lastExn.reset();

  // 1. Resolve imports.
  std::vector<std::pair<uint32_t, uint64_t>> linked;  // functions of other instances
  for (size_t i = 0; i < _mod->imports.size(); i++) {
    const Import& imp = _mod->imports[i];
    const std::string key = imports.key(*_mod, i);
    switch (imp.kind) {
    case 0: {  // func
      if (const auto ref = imports.funcRefs.find(key); ref != imports.funcRefs.end()) {
        if (!isA(*funcCell(ref->second), imp.typeIdx))
          return fail("func import type mismatch: " + key);
        linked.emplace_back((uint32_t)_hostFuncs.size(), ref->second);
        _hostFuncs.emplace_back();
        _fastHosts.emplace_back();
        break;
      }
      auto it = imports.funcs.find(key);
      auto fit = imports.fastFuncs.find(key);
      if (imp.isDirect && fit != imports.fastFuncs.end()) {
        _hostFuncs.emplace_back();
        _fastHosts.push_back(fit->second);
        break;
      }
      if (it == imports.funcs.end() || !it->second)
        return fail("missing func import: " + key);
      auto tit = imports.funcTypes.find(key);
      if (tit != imports.funcTypes.end() && imp.typeIdx < _mod->types.size()) {
        if (!(tit->second == _mod->types[imp.typeIdx]))
          return fail("func import type mismatch: " + key);
      }
      _hostFuncs.push_back(it->second);
      _fastHosts.push_back(fit != imports.fastFuncs.end() ? fit->second : FastHost{});
      break;
    }
    case 1: {  // table
      auto it = imports.tables.find(key);
      if (it == imports.tables.end() || !it->second)
        return fail("missing table import: " + key);
      const auto& tbl = it->second;
      if (const char* why = tbl->mismatch(imp.tableElemType, imp.tableLimits))
        return fail(std::string("table import, ") + why + ": " + key);
      _tables.push_back(tbl);
      break;
    }
    case 2: {  // memory
      auto it = imports.memories.find(key);
      if (it == imports.memories.end() || !it->second)
        return fail("missing memory import: " + key);
      const auto& mem = it->second;
      if (const char* why = mem->mismatch(imp.memLimits))
        return fail(std::string("memory import, ") + why + ": " + key);
      _mems.push_back(mem);
      break;
    }
    case 3: {  // global
      auto it = imports.globals.find(key);
      if (it == imports.globals.end() || !it->second)
        return fail("missing global import: " + key);
      const auto& g = it->second;
      if (g->mut_ != imp.globalMut || (g->mut_ ? g->type != imp.globalType : !isSubtype(g->type, imp.globalType)))
        return fail("global import type/mutability mismatch: " + key);
      _globals.push_back(g);
      break;
    }
    case 4: {  // tag
      auto it = imports.tags.find(key);
      if (it == imports.tags.end() || !it->second)
        return fail("missing tag import: " + key);
      if (imp.typeIdx >= _mod->types.size())
        return fail("invalid tag import type: " + key);
      if (it->second->rtt != _mod->rtts[imp.typeIdx])
        return fail("tag import type mismatch: " + key);
      _tags.push_back(it->second);
      break;
    }
    default: return fail("unknown import kind");
    }
  }

  // 2. Allocate defined memories.
  _failure = Failure::Memory;
  for (const MemDef& md : _mod->memories) {
    auto m = std::make_shared<Memory>();
    if (!m->init(md.limits.min, md.limits.max, md.limits.hasMax, md.limits.shared, md.limits.is64))
      return fail("failed to initialize wasm memory");
    _mems.push_back(std::move(m));
  }

  // 2b. Compile module (using guard-page elision only on 64-bit hosts when memory 0 is guarded).
  CodeOptions options;
  options.verifyIR = verifyIR;
  options.guardMem0 = sizeof(void*) >= 8 && !_mems.empty() && _mems[0] && _mems[0]->isGuarded();
  options.isPolled = (bool)(_poll = imports.poll);
  options.tier = imports.tier;
  _helpers = imports.helpers;
  std::string compErr;
  _failure = Failure::Compile;
  _compiled = _mod->compiled(options, compErr);
  if (!_compiled)
    return fail(compErr.empty() ? "wasm JIT compilation failed" : compErr);
  _compiled->users.push_back(this);
  linkFunctions();
  for (const auto& [func, ref] : linked)
    _funcCells[func] = *funcCell(ref);

  // 3. Allocate defined tables.
  _failure = Failure::Trap;  // all that can fail from here on
  for (const TableDef& td : _mod->tables) {
    if (td.limits.min > Table::MAX_SIZE)
      return fail("initial size of a table is over the limit");
    auto tbl = std::make_shared<Table>(td.elemType, (uint32_t)td.limits.min, td.limits.max, td.limits.hasMax, td.limits.is64);
    if (td.hasInit && td.limits.min > 0) {
      Val iv;
      if (!evalConstExpr(td.init, td.elemType, iv, outError))
        return false;
      tbl->fill(0, tableEntry(td.elemType, iv.u.raw), (uint32_t)td.limits.min);
    }
    _tables.push_back(std::move(tbl));
  }

  // 4. Initialize defined globals.
  for (const GlobalDef& gd : _mod->globals) {
    Val initVal;
    if (!evalConstExpr(gd.init, gd.type, initVal, outError))
      return false;
    _globals.push_back(std::make_shared<Global>(gd.type, gd.mut_, initVal));
  }

  // 4b. Allocate defined exception tags.
  for (uint32_t tidx : _mod->tags)
    _tags.push_back(std::make_shared<Tag>(_mod->rtts[tidx]));

  // Sync context before active element segments expose ownerCtx = &_ctx in imported tables.
  _memViews.assign(_mems.size(), {});
  _tableViews.assign(_tables.size(), {});
  syncCtx();
  for (const auto& m : _mems)
    m->attach(this);
  for (const auto& t : _tables)
    t->attach(this);

  // 5. Evaluate element segments and apply active ones.
  _elemDropped.assign(_mod->elems.size(), false);
  _elemValues.resize(_mod->elems.size());
  for (size_t i = 0; i < _mod->elems.size(); i++) {
    const ElemSeg& seg = _mod->elems[i];
    auto& vals = _elemValues[i];
    if (seg.usesExprs) {
      vals.reserve(seg.elemExprs.size());
      for (const ConstExpr& ce : seg.elemExprs) {
        Val v;
        if (!evalConstExpr(ce, seg.elemType, v, outError))
          return false;
        vals.push_back(tableEntry(seg.elemType, v.u.raw));
      }
    } else {
      vals.reserve(seg.funcIndices.size());
      for (uint32_t fidx : seg.funcIndices)
        vals.push_back(tableEntry(ValType::FuncRef, funcRef(fidx)));
    }

    if (seg.mode == 0) {  // active
      Val offVal;
      if (seg.tableIdx >= _tables.size())
        return fail("element segment out of bounds");
      const bool is64 = _tables[seg.tableIdx]->is64();
      if (!evalConstExpr(seg.offset, is64 ? ValType::I64 : ValType::I32, offVal, outError))
        return false;
      const uint64_t off = is64 ? (uint64_t)offVal.u.i64 : (uint32_t)offVal.u.i32, size = _tables[seg.tableIdx]->size();
      if (off > size || size - off < vals.size())
        return fail("element segment out of bounds");
      for (size_t k = 0; k < vals.size(); k++)
        _tables[seg.tableIdx]->set((uint32_t)(off + k), vals[k]);
      _elemDropped[i] = true;
    } else if (seg.mode == 2) {  // declarative
      _elemDropped[i] = true;
    }
  }

  // 6. Apply active data segments.
  _dataDropped.assign(_mod->datas.size(), false);
  for (size_t i = 0; i < _mod->datas.size(); i++) {
    const DataSeg& seg = _mod->datas[i];
    if (seg.mode == 0) {  // active
      if (seg.memIdx >= _mems.size() || !_mems[seg.memIdx])
        return fail("data segment out of bounds");
      bool is64 = _mems[seg.memIdx]->is64();
      Val offVal;
      if (!evalConstExpr(seg.offset, is64 ? ValType::I64 : ValType::I32, offVal, outError))
        return false;
      uint64_t off = is64 ? (uint64_t)offVal.u.i64 : (uint64_t)(uint32_t)offVal.u.i32;
      size_t memSz = _mems[seg.memIdx]->byteSize();
      if (off > memSz || memSz - off < seg.bytes.size())
        return fail("data segment out of bounds");
      if (!seg.bytes.empty())
        std::memcpy(_mems[seg.memIdx]->data() + (size_t)off, seg.bytes.data(), seg.bytes.size());
      _dataDropped[i] = true;
    }
  }

  // 7. Allocate marshaling buffers and sync WasmCtx.
  size_t maxTagParams = 0;
  for (const auto& t : _tags)
    if (t && t->type.params.size() > maxTagParams)
      maxTagParams = t->type.params.size();
  size_t argSlots = std::max<size_t>(64, std::max((size_t)_compiled->maxParams, maxTagParams + 1) * 2);
  size_t retSlots = std::max<size_t>(64, std::max((size_t)_compiled->maxResults, maxTagParams + 1) * 2);
  _argBuf.assign(argSlots, 0);
  _retBuf.assign(retSlots, 0);
  syncCtx();

  // 8. Run start function if present.
  if (_mod->startFunc >= 0) {
    std::vector<Val> noArgs, noRes;
    if (!callFuncIndex((uint32_t)_mod->startFunc, noArgs, noRes, outError))
      return false;
  }
  return true;
}

bool Instance::instantiate(std::shared_ptr<Module> mod, const std::unordered_map<std::string, HostFunc>& hostFuncs,
                           std::shared_ptr<Memory> externalMem, std::string* outError, bool verifyIR) {
  HostImports hi;
  hi.funcs = hostFuncs;
  if (externalMem && mod) {
    for (const Import& imp : mod->imports)
      if (imp.kind == 2)
        hi.memories[imp.module + "." + imp.name] = externalMem;
  }
  return instantiate(std::move(mod), hi, outError, verifyIR);
}

void Instance::syncCtx() {
  takeCode();
  _globalPtrs.resize(_globals.size());
  for (size_t i = 0; i < _globals.size(); i++)
    _globalPtrs[i] = _globals[i] ? _globals[i]->storage : nullptr;

  _ctx.globalPtrs = _globalPtrs.empty() ? nullptr : _globalPtrs.data();
  _ctx.tables = _tableViews.empty() ? nullptr : _tableViews.data();
  _ctx.numTables = (uint32_t)_tableViews.size();
  _ctx.codeFns = _compiled ? _compiled->codeFns.data() : nullptr;
  _ctx.argBuf = _argBuf.empty() ? nullptr : _argBuf.data();
  _ctx.retBuf = _retBuf.empty() ? nullptr : _retBuf.data();
  _ctx.inst = this;
  _ctx.heap = _heap.get();
  _ctx.gcFree = _heap ? _heap->freeCells() : nullptr;
  _ctx.numMems = (uint32_t)_memViews.size();
  _ctx.mems = _memViews.empty() ? nullptr : _memViews.data();
  _ctx.stackLimit = vmGetStackLimit();
  _ctx.fastHosts = _fastHosts.empty() ? nullptr : _fastHosts.data();
}

// Code of other threads may run with a shared memory, which grows but never moves
void Instance::placeMemory(const Memory& mem, size_t bytes) {
  const auto place = [&](uint8_t*& base, uint64_t& size) {
    if (!mem.isShared() || !base)
      base = const_cast<uint8_t*>(mem.data());
    __atomic_store_n(&size, (uint64_t)bytes, __ATOMIC_RELEASE);
  };
  for (size_t i = 0; i < _mems.size(); i++)
    if (_mems[i].get() == &mem) {
      place(_memViews[i].base, _memViews[i].size);
      if (!i)
        place(_ctx.memBase, _ctx.memSize);
    }
}

void Instance::placeTable(Table& table) {
  for (size_t i = 0; i < _tables.size(); i++)
    if (_tables[i].get() == &table) {
      _tableViews[i].entries = table.data();
      _tableViews[i].len = table.size();
    }
}

void Instance::leaveViews() {
  for (const auto& m : _mems)
    m->detach(this);
  for (const auto& t : _tables)
    t->detach(this);
  _ctx.memBase = nullptr;
  _ctx.memSize = 0;
}

[[gnu::noinline]] int Instance::invokeEntryWithTrap(EntryFn entry, uint64_t* rawArgs, uint64_t* rawRes, void* fn) {
  JumpFrame frame;
  link(frame, &_ctx, nullptr, nullptr);
  int code = WASM_SETJMP(frame.env);
  if (code != 0) {
    unlink(frame);
      return code;
  }
  entry(&_ctx, rawArgs, rawRes, fn);
  unlink(frame);
  return 0;
}

void Instance::enter(EntryFn entry, void* fn, uint64_t* args, uint64_t* res, TrapExit leave, void* host) {
  takeCode();
  TrapFrame frame;
  link(frame, &_ctx, leave, host);
  entry(&_ctx, args, res, fn);
  unlink(frame);
}

bool Instance::callRaw(uint32_t funcIdx, uint64_t* args, uint64_t* res, std::string& err) {
  void* const fn = codeOf(funcIdx, err);
  const EntryFn entry = fn ? entryOf(funcIdx, err) : nullptr;
  if (!entry)
    return false;
  takeCode();
  const int trap = invokeEntryWithTrap(entry, args, res, fn);
  if (trap)
    err = trapMessage(trap);
  return !trap;
}

bool Instance::call(const std::string& exportName, const std::vector<Val>& args, std::vector<Val>& results,
                    std::string* outError) {
  if (!_mod) {
    if (outError)
      *outError = "instance not initialized";
    return false;
  }
  for (const Export& ex : _mod->exports)
    if (ex.kind == 0 && ex.name == exportName)
      return callFuncIndex(ex.index, args, results, outError);
  if (outError)
    *outError = "unknown wasm export: " + exportName;
  return false;
}

bool Instance::callFuncIndex(uint32_t funcIdx, const std::vector<Val>& args, std::vector<Val>& results,
                             std::string* outError) {
  std::string why;
  if (!_compiled || funcIdx >= _compiled->funcTypeIds.size()) {
    if (outError)
      *outError = "invalid wasm function index";
    return false;
  }
  const FuncType& ft = _mod->types[_compiled->funcTypeIds[funcIdx]];

  std::vector<uint64_t> rawArgs(ft.params.size() * 2, 0);
  for (size_t i = 0; i < ft.params.size(); i++) {
    if (i < args.size()) {
      if (ft.params[i] == ValType::V128) {
        std::memcpy(&rawArgs[2 * i], &args[i].v128, 16);
      } else {
        rawArgs[2 * i] = args[i].toRawSlot();
        rawArgs[2 * i + 1] = 0;
      }
    } else if (isRefType(ft.params[i])) {
      rawArgs[2 * i] = REF_NULL;
    }
  }

  std::vector<uint64_t> rawRes(ft.results.size() * 2, 0);
  if (!callRaw(funcIdx, rawArgs.data(), rawRes.data(), why)) {
    if (outError)
      *outError = why;
    return false;
  }

  results.clear();
  results.reserve(ft.results.size());
  for (size_t i = 0; i < ft.results.size(); i++) {
    if (ft.results[i] == ValType::V128) {
      Val r;
      r.type = ValType::V128;
      std::memcpy(r.v128.u8, &rawRes[2 * i], 16);
      results.push_back(r);
    } else {
      results.push_back(Val::fromRawSlot(ft.results[i], rawRes[2 * i]));
    }
  }
  return true;
}

int64_t Instance::growMemory(uint32_t memIdx, uint64_t delta) {
  if (memIdx >= _mems.size() || !_mems[memIdx])
    return -1;
  return _mems[memIdx]->grow(delta);
}

void Instance::memInit(uint32_t dataIdx, uint32_t memIdx, uint64_t dst, uint32_t src, uint32_t len) {
  if (memIdx >= _mems.size() || !_mems[memIdx] || dataIdx >= _mod->datas.size())
    rivr_wasm_trap(&_ctx, TRAP_OOB_MEM);
  size_t segLen = _dataDropped[dataIdx] ? 0 : _mod->datas[dataIdx].bytes.size();
  size_t memSz = _mems[memIdx]->byteSize();
  if ((uint64_t)src + len > segLen || dst > memSz || memSz - dst < len)
    rivr_wasm_trap(&_ctx, TRAP_OOB_MEM);
  if (len > 0)
    std::memcpy(_mems[memIdx]->data() + (size_t)dst, _mod->datas[dataIdx].bytes.data() + src, len);
}

void Instance::dataDrop(uint32_t dataIdx) {
  if (dataIdx < _dataDropped.size())
    _dataDropped[dataIdx] = true;
}

void Instance::tableInit(uint32_t tblIdx, uint32_t elemIdx, uint32_t dst, uint32_t src, uint32_t len) {
  if (tblIdx >= _tables.size() || elemIdx >= _elemValues.size())
    rivr_wasm_trap(&_ctx, TRAP_OOB_TABLE);
  size_t elemLen = _elemDropped[elemIdx] ? 0 : _elemValues[elemIdx].size();
  if ((uint64_t)src + len > elemLen || (uint64_t)dst + len > _tables[tblIdx]->size())
    rivr_wasm_trap(&_ctx, TRAP_OOB_TABLE);
  for (uint32_t i = 0; i < len; i++)
    _tables[tblIdx]->set(dst + i, _elemValues[elemIdx][src + i]);
}

void Instance::elemDrop(uint32_t elemIdx) {
  if (elemIdx < _elemDropped.size())
    _elemDropped[elemIdx] = true;
}

void Instance::tableCopy(uint32_t dstTbl, uint32_t srcTbl, uint32_t dst, uint32_t src, uint32_t len) {
  if (dstTbl >= _tables.size() || srcTbl >= _tables.size())
    rivr_wasm_trap(&_ctx, TRAP_OOB_TABLE);
  if (!_tables[dstTbl]->copyFrom(*_tables[srcTbl], dst, src, len))
    rivr_wasm_trap(&_ctx, TRAP_OOB_TABLE);
}

int32_t Instance::tableGrow(uint32_t tblIdx, uint64_t initRef, uint32_t delta) {
  if (tblIdx >= _tables.size())
    return -1;
  return _tables[tblIdx]->grow(delta, tableEntry(_tables[tblIdx]->elemType(), initRef));
}

void Instance::tableFill(uint32_t tblIdx, uint32_t dst, uint64_t valRef, uint32_t len) {
  if (tblIdx >= _tables.size())
    rivr_wasm_trap(&_ctx, TRAP_OOB_TABLE);
  if (!_tables[tblIdx]->fill(dst, tableEntry(_tables[tblIdx]->elemType(), valRef), len))
    rivr_wasm_trap(&_ctx, TRAP_OOB_TABLE);
}

void Instance::invokeHost(uint32_t importIdx, uint32_t nArgs) {
  if (!callHost(importIdx, nArgs))
    raiseHostError();
}

bool Instance::callHost(uint32_t importIdx, uint32_t nArgs) {
  auto keepSelf = weak_from_this().lock();
  if (importIdx >= _hostFuncs.size() || !_hostFuncs[importIdx])
    return false;
  const FuncType& ft = _mod->types[_compiled->funcTypeIds[importIdx]];
  std::vector<Val> args(nArgs);
  for (uint32_t i = 0; i < nArgs && i < ft.params.size(); i++) {
    if (ft.params[i] == ValType::V128) {
      args[i].type = ValType::V128;
      std::memcpy(args[i].v128.u8, &_argBuf[2 * i], 16);
    } else {
      args[i] = Val::fromRawSlot(ft.params[i], _argBuf[2 * i]);
    }
  }
  std::vector<Val> res;
  auto hostFn = _hostFuncs[importIdx];
  if (!hostFn(args, res))
    return false;
  if (_retBuf.size() < ft.results.size() * 2)
    _retBuf.resize(ft.results.size() * 2, 0);
  for (size_t i = 0; i < ft.results.size(); i++) {
    if (i < res.size()) {
      if (ft.results[i] == ValType::V128) {
        std::memcpy(&_retBuf[2 * i], &res[i].v128, 16);
      } else {
        _retBuf[2 * i] = res[i].toRawSlot();
        _retBuf[2 * i + 1] = 0;
      }
    } else {
      _retBuf[2 * i] = isRefType(ft.results[i]) ? REF_NULL : 0;
      _retBuf[2 * i + 1] = 0;
    }
  }
  takeCode();
  return true;
}

// Keeps an exception as long as code can refer to it: an exnref for good, others until the outermost call returns
WasmException* Instance::holdException(std::shared_ptr<WasmException> ex) {
  if (_exnArena.size() >= _exnLimit) {
    _exnArena.erase(std::remove_if(_exnArena.begin(), _exnArena.end(),
                                   [](const auto& e) { return !e->isRef && e->activation != gCalls.activation; }),
                    _exnArena.end());
    _exnLimit = std::max<size_t>(64, _exnArena.size() * 2);
  }
  ex->activation = gCalls.activation;
  ex->holder = this;
  if (_exnArena.empty() || _exnArena.back() != ex)
    _exnArena.push_back(std::move(ex));
  return _exnArena.back().get();
}

// Goes to the innermost handler; the frames that are left run no destructors
void Instance::raise(WasmException* ex) {
  if (ExnFrame* f = gCalls.exn) {
    gCalls.exn = f->prev;
    f->caughtExn = ex;
    WASM_LONGJMP(f->env, TRAP_EXCEPTION);
  }
  if (gCalls.trap)
    gCalls.trap->activeCtx->inst->_lastExn = ex->shared_from_this();  // who entered the code asks the instance it entered
  rivr_wasm_trap(&_ctx, TRAP_EXCEPTION);
}

void Instance::throwTag(uint32_t tagIdx) {
  if (tagIdx >= _tags.size() || !_tags[tagIdx])
    rivr_wasm_trap(&_ctx, TRAP_UNREACHABLE);
  auto make = [&] {
    auto ex = std::make_shared<WasmException>();
    ex->tag = _tags[tagIdx];
    const std::vector<ValType>& params = ex->tag->type.params;
    ex->payload.resize(params.size());
    for (size_t i = 0; i < params.size(); i++) {
      if (params[i] == ValType::V128) {
        ex->payload[i].type = params[i];
        std::memcpy(ex->payload[i].v128.u8, &_argBuf[2 * i], 16);
      } else {
        ex->payload[i] = Val::fromRawSlot(params[i], _argBuf[2 * i]);
      }
    }
    return holdException(std::move(ex));
  };
  raise(make());
}

void Instance::raiseHostError() {
  if (_hostExn) {
    WasmException* ex = holdException(std::move(_hostExn));
    raise(ex);
  }
  rivr_wasm_trap(&_ctx, TRAP_HOST_ERROR);
}

void Instance::throwRef(uint64_t exnRef) {
  if (exnRef == REF_NULL)
    rivr_wasm_trap(&_ctx, TRAP_NULL_EXN);
  WasmException* ex = holdException(reinterpret_cast<WasmException*>(static_cast<uintptr_t>(exnRef))->shared_from_this());
  raise(ex);
}

uint64_t Instance::matchException(ExnFrame* frame, int32_t tagIdx, uint32_t withRef) {
  if (!frame || !frame->caughtExn)
    return 0;
  auto* ex = static_cast<WasmException*>(frame->caughtExn);
  if (tagIdx >= 0) {
    if ((size_t)tagIdx >= _tags.size() || !_tags[tagIdx] || !ex->tag || ex->tag.get() != _tags[tagIdx].get())
      return 0;
  }
  if (ex->holder != this)
    holdException(ex->shared_from_this());
  size_t nPayload = (tagIdx >= 0) ? ex->payload.size() : 0;
  size_t needSlots = (nPayload + (withRef ? 1 : 0)) * 2;
  if (_retBuf.size() < needSlots) {
    _retBuf.resize(needSlots, 0);
    _ctx.retBuf = _retBuf.data();
  }
  for (size_t k = 0; k < nPayload; k++) {
    if (ex->payload[k].type == ValType::V128) {
      std::memcpy(&_retBuf[2 * k], &ex->payload[k].v128, 16);
    } else {
      _retBuf[2 * k] = ex->payload[k].toRawSlot();
      _retBuf[2 * k + 1] = 0;
    }
  }
  if (withRef != 0) {
    ex->isRef = true;
    _retBuf[2 * nPayload] = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(ex));
    _retBuf[2 * nPayload + 1] = 0;
  }
  return 1;
}

// ============================================================================
// C-callable runtime helpers invoked by JIT-compiled Wasm code
// ============================================================================

namespace {

inline uint8_t* checkAtomicBounds(WasmCtx* ctx, uint32_t memIdx, uint64_t addr, uint32_t sz) {
  if (sz == 0 || (sz & (sz - 1)) != 0 || (addr & (sz - 1)) != 0)
    rivr_wasm_trap(ctx, TRAP_UNALIGNED_ATOMIC);
  if (!ctx || memIdx >= ctx->numMems || !ctx->mems[memIdx].base || addr > ctx->mems[memIdx].size ||
      ctx->mems[memIdx].size - addr < sz)
    rivr_wasm_trap(ctx, TRAP_OOB_MEM);
  return ctx->mems[memIdx].base + (size_t)addr;
}

template <typename T>
inline T swapLe(T v) {
  if constexpr (!kHostBigEndian || sizeof(T) == 1)
    return v;
  else if constexpr (sizeof(T) == 2)
    return bswap16(v);
  else if constexpr (sizeof(T) == 4)
    return bswap32(v);
  else
    return bswap64(v);
}

template <typename T>
inline uint64_t doAtomicRmw(uint8_t* ptr, uint64_t val, uint32_t opKind) {
  auto* p = reinterpret_cast<T*>(ptr);
  T v = static_cast<T>(val);
  if constexpr (kHostBigEndian && sizeof(T) > 1) {
    if (opKind == 0 || opKind == 1) {
      T curLe = __atomic_load_n(p, __ATOMIC_SEQ_CST);
      for (;;) {
        T cur = swapLe(curLe);
        T nxt = (opKind == 0) ? (T)(cur + v) : (T)(cur - v);
        T nxtLe = swapLe(nxt);
        if (__atomic_compare_exchange_n(p, &curLe, nxtLe, true, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
          return cur;
      }
    }
    T vLe = swapLe(v);
    T oldLe = 0;
    switch (opKind) {
    case 2: oldLe = __atomic_fetch_and(p, vLe, __ATOMIC_SEQ_CST); break;
    case 3: oldLe = __atomic_fetch_or(p, vLe, __ATOMIC_SEQ_CST); break;
    case 4: oldLe = __atomic_fetch_xor(p, vLe, __ATOMIC_SEQ_CST); break;
    case 5: oldLe = __atomic_exchange_n(p, vLe, __ATOMIC_SEQ_CST); break;
    default: return 0;
    }
    return swapLe(oldLe);
  }
  switch (opKind) {
  case 0: return __atomic_fetch_add(p, v, __ATOMIC_SEQ_CST);
  case 1: return __atomic_fetch_sub(p, v, __ATOMIC_SEQ_CST);
  case 2: return __atomic_fetch_and(p, v, __ATOMIC_SEQ_CST);
  case 3: return __atomic_fetch_or(p, v, __ATOMIC_SEQ_CST);
  case 4: return __atomic_fetch_xor(p, v, __ATOMIC_SEQ_CST);
  case 5: return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST);
  default: return 0;
  }
}

template <typename T>
inline uint64_t doAtomicCmpxchg(uint8_t* ptr, uint64_t expected, uint64_t rep) {
  auto* p = reinterpret_cast<T*>(ptr);
  T exp = swapLe(static_cast<T>(expected));
  T r = swapLe(static_cast<T>(rep));
  __atomic_compare_exchange_n(p, &exp, r, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
  return swapLe(exp);
}

}  // namespace

extern "C" {

void rivr_wasm_trap(WasmCtx* ctx, int32_t code) {
  (void)ctx;
  if (gCalls.trap)
    leaveByTrap(gCalls.trap, code);
  std::abort();
}

int64_t rivr_wasm_mem_grow(WasmCtx* ctx, uint32_t memIdx, uint64_t delta) {
  return ctx->inst->growMemory(memIdx, delta);
}

void rivr_wasm_mem_copy(WasmCtx* ctx, uint32_t dstMem, uint32_t srcMem, uint64_t dst, uint64_t src, uint64_t len) {
  if (!ctx || dstMem >= ctx->numMems || srcMem >= ctx->numMems)
    rivr_wasm_trap(ctx, TRAP_OOB_MEM);
  const MemView& dm = ctx->mems[dstMem];
  const MemView& sm = ctx->mems[srcMem];
  if (dst > dm.size || dm.size - dst < len || src > sm.size || sm.size - src < len)
    rivr_wasm_trap(ctx, TRAP_OOB_MEM);
  if (len)
    std::memmove(dm.base + (size_t)dst, sm.base + (size_t)src, (size_t)len);
}

void rivr_wasm_mem_fill(WasmCtx* ctx, uint32_t memIdx, uint64_t dst, uint32_t val, uint64_t len) {
  if (!ctx || memIdx >= ctx->numMems)
    rivr_wasm_trap(ctx, TRAP_OOB_MEM);
  const MemView& m = ctx->mems[memIdx];
  if (dst > m.size || m.size - dst < len)
    rivr_wasm_trap(ctx, TRAP_OOB_MEM);
  if (len)
    std::memset(m.base + (size_t)dst, (int)(val & 0xFFu), (size_t)len);
}

void rivr_wasm_mem_init(WasmCtx* ctx, uint32_t dataIdx, uint32_t memIdx, uint64_t dst, uint32_t src, uint32_t len) {
  ctx->inst->memInit(dataIdx, memIdx, dst, src, len);
}

void rivr_wasm_data_drop(WasmCtx* ctx, uint32_t dataIdx) {
  ctx->inst->dataDrop(dataIdx);
}

void rivr_wasm_table_init(WasmCtx* ctx, uint32_t tblIdx, uint32_t elemIdx, uint32_t dst, uint32_t src, uint32_t len) {
  ctx->inst->tableInit(tblIdx, elemIdx, dst, src, len);
}

void rivr_wasm_elem_drop(WasmCtx* ctx, uint32_t elemIdx) {
  ctx->inst->elemDrop(elemIdx);
}

void rivr_wasm_table_copy(WasmCtx* ctx, uint32_t dstTbl, uint32_t srcTbl, uint32_t dst, uint32_t src, uint32_t len) {
  ctx->inst->tableCopy(dstTbl, srcTbl, dst, src, len);
}

int32_t rivr_wasm_table_grow(WasmCtx* ctx, uint32_t tblIdx, uint64_t initRef, uint32_t delta) {
  return ctx->inst->tableGrow(tblIdx, initRef, delta);
}

void rivr_wasm_table_fill(WasmCtx* ctx, uint32_t tblIdx, uint32_t dst, uint64_t valRef, uint32_t len) {
  ctx->inst->tableFill(tblIdx, dst, valRef, len);
}

void rivr_wasm_host_call(WasmCtx* ctx, uint32_t importIdx, uint32_t nArgs) {
  ctx->inst->invokeHost(importIdx, nArgs);
}

double rivr_wasm_f64_nearest(double x) {
  if (std::isnan(x) || std::isinf(x) || x == 0.0)
    return x;
  double a = std::fabs(x);
  if (a >= 4503599627370496.0)
    return x;
  double t = std::trunc(a);
  double diff = a - t;
  if (diff > 0.5 || (diff == 0.5 && std::fmod(t, 2.0) != 0.0))
    t += 1.0;
  return std::copysign(t, x);
}

float rivr_wasm_f32_nearest(float x) {
  if (std::isnan(x) || std::isinf(x) || x == 0.0f)
    return x;
  float a = std::fabs(x);
  if (a >= 8388608.0f)
    return x;
  float t = std::trunc(a);
  float diff = a - t;
  if (diff > 0.5f || (diff == 0.5f && std::fmod(t, 2.0f) != 0.0f))
    t += 1.0f;
  return std::copysign(t, x);
}

// Exception handling (Wasm 3.0 try_table / throw / throw_ref)

void rivr_wasm_exn_push(ExnFrame* frame) {
  frame->prev = gCalls.exn;
  frame->caughtExn = nullptr;
  gCalls.exn = frame;
}

void rivr_wasm_exn_pop(ExnFrame* frame) {
  if (gCalls.exn == frame)
    gCalls.exn = frame->prev;
}

void rivr_wasm_throw(WasmCtx* ctx, uint32_t tagIdx) {
  ctx->inst->throwTag(tagIdx);
}

void rivr_wasm_throw_ref(WasmCtx* ctx, uint64_t exnRef) {
  ctx->inst->throwRef(exnRef);
}

uint64_t rivr_wasm_exn_match(WasmCtx* ctx, ExnFrame* frame, int32_t tagIdx, uint32_t withRef) {
  return ctx->inst->matchException(frame, tagIdx, withRef);
}

void rivr_wasm_exn_rethrow(WasmCtx* ctx, ExnFrame* frame) {
  ctx->inst->throwRef(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(frame->caughtExn)));
}

// Threads / Atomics

uint32_t rivr_wasm_atomic_notify(WasmCtx* ctx, uint32_t memIdx, uint64_t addr, uint32_t count) {
  checkAtomicBounds(ctx, memIdx, addr, 4);
  auto mem = ctx->inst->memory(memIdx);
  if (!mem || !mem->isShared())
    return 0;
  return mem->atomicNotify(addr, count);
}

int32_t rivr_wasm_atomic_wait32(WasmCtx* ctx, uint32_t memIdx, uint64_t addr, int32_t expected, int64_t timeoutNs) {
  checkAtomicBounds(ctx, memIdx, addr, 4);
  auto mem = ctx->inst->memory(memIdx);
  if (!mem || !mem->isShared())
    rivr_wasm_trap(ctx, TRAP_HOST_ERROR);
  int32_t res = mem->atomicWait32(addr, expected, timeoutNs, [](void* d) -> bool {
    return static_cast<Instance*>(d)->checkStop();
  }, ctx->inst);
  if (res == -2)
    rivr_wasm_trap(ctx, TRAP_ENDED);
  return res;
}

int32_t rivr_wasm_atomic_wait64(WasmCtx* ctx, uint32_t memIdx, uint64_t addr, int64_t expected, int64_t timeoutNs) {
  checkAtomicBounds(ctx, memIdx, addr, 8);
  auto mem = ctx->inst->memory(memIdx);
  if (!mem || !mem->isShared())
    rivr_wasm_trap(ctx, TRAP_HOST_ERROR);
  int32_t res = mem->atomicWait64(addr, expected, timeoutNs, [](void* d) -> bool {
    return static_cast<Instance*>(d)->checkStop();
  }, ctx->inst);
  if (res == -2)
    rivr_wasm_trap(ctx, TRAP_ENDED);
  return res;
}

void rivr_wasm_atomic_fence() {
  __atomic_thread_fence(__ATOMIC_SEQ_CST);
}

uint64_t rivr_wasm_atomic_load(WasmCtx* ctx, uint32_t memIdx, uint64_t addr, uint32_t sz) {
  uint8_t* ptr = checkAtomicBounds(ctx, memIdx, addr, sz);
  switch (sz) {
  case 1: return __atomic_load_n(reinterpret_cast<const uint8_t*>(ptr), __ATOMIC_SEQ_CST);
  case 2: return leToHost16(__atomic_load_n(reinterpret_cast<const uint16_t*>(ptr), __ATOMIC_SEQ_CST));
  case 4: return leToHost32(__atomic_load_n(reinterpret_cast<const uint32_t*>(ptr), __ATOMIC_SEQ_CST));
  case 8: return leToHost64(__atomic_load_n(reinterpret_cast<const uint64_t*>(ptr), __ATOMIC_SEQ_CST));
  default: rivr_wasm_trap(ctx, TRAP_UNALIGNED_ATOMIC); return 0;
  }
}

void rivr_wasm_atomic_store(WasmCtx* ctx, uint32_t memIdx, uint64_t addr, uint64_t val, uint32_t sz) {
  uint8_t* ptr = checkAtomicBounds(ctx, memIdx, addr, sz);
  switch (sz) {
  case 1: __atomic_store_n(reinterpret_cast<uint8_t*>(ptr), (uint8_t)val, __ATOMIC_SEQ_CST); break;
  case 2: __atomic_store_n(reinterpret_cast<uint16_t*>(ptr), hostToLe16((uint16_t)val), __ATOMIC_SEQ_CST); break;
  case 4: __atomic_store_n(reinterpret_cast<uint32_t*>(ptr), hostToLe32((uint32_t)val), __ATOMIC_SEQ_CST); break;
  case 8: __atomic_store_n(reinterpret_cast<uint64_t*>(ptr), hostToLe64(val), __ATOMIC_SEQ_CST); break;
  default: rivr_wasm_trap(ctx, TRAP_UNALIGNED_ATOMIC); break;
  }
}

// opSz encoding: (opKind << 4) | byteSize
//   opKind: 0=add, 1=sub, 2=and, 3=or, 4=xor, 5=xchg
//   byteSize: 1, 2, 4, or 8
uint64_t rivr_wasm_atomic_rmw(WasmCtx* ctx, uint32_t memIdx, uint64_t addr, uint64_t val, uint32_t opSz) {
  uint32_t opKind = opSz >> 4;
  uint32_t sz = opSz & 0xFu;
  uint8_t* ptr = checkAtomicBounds(ctx, memIdx, addr, sz);
  switch (sz) {
  case 1: return doAtomicRmw<uint8_t>(ptr, val, opKind);
  case 2: return doAtomicRmw<uint16_t>(ptr, val, opKind);
  case 4: return doAtomicRmw<uint32_t>(ptr, val, opKind);
  case 8: return doAtomicRmw<uint64_t>(ptr, val, opKind);
  default: rivr_wasm_trap(ctx, TRAP_UNALIGNED_ATOMIC); return 0;
  }
}

uint64_t rivr_wasm_atomic_cmpxchg(WasmCtx* ctx, uint32_t memIdx, uint64_t addr, uint64_t expected, uint64_t rep,
                                  uint32_t sz) {
  uint8_t* ptr = checkAtomicBounds(ctx, memIdx, addr, sz);
  switch (sz) {
  case 1: return doAtomicCmpxchg<uint8_t>(ptr, expected, rep);
  case 2: return doAtomicCmpxchg<uint16_t>(ptr, expected, rep);
  case 4: return doAtomicCmpxchg<uint32_t>(ptr, expected, rep);
  case 8: return doAtomicCmpxchg<uint64_t>(ptr, expected, rep);
  default: rivr_wasm_trap(ctx, TRAP_UNALIGNED_ATOMIC); return 0;
  }
}

}  // extern "C"

}  // namespace rivr_wasm
