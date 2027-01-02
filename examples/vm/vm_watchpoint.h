// rivr - zero-branch watchpoint & safepoint guard pages via Op::LoadTrap + SIGSEGV trap tables
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include "codegen/jit.h"
#include "codegen/obj.h"
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

#if defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__))
#define RIVR_VM_WATCHPAGE_SUPPORTED 1
#include <signal.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>
#else
#define RIVR_VM_WATCHPAGE_SUPPORTED 0
#endif

// Process-wide async-signal-safe SIGSEGV trap table registry for Op::LoadTrap / Op::StoreTrap.
// Uses a lock-free atomic singly-linked list so the signal handler never locks or allocates.
class VmTrapRegistry {
public:
  struct Node {
    uintptr_t textLo = 0;
    uintptr_t textHi = 0;
    std::vector<TrapSite> sites;
    std::atomic<bool> active{false};
    Node* next = nullptr;
  };
  using Handle = Node*;

  static VmTrapRegistry& instance() {
    static VmTrapRegistry reg;
    return reg;
  }

  static constexpr bool supported() { return RIVR_VM_WATCHPAGE_SUPPORTED != 0; }

  bool active() const { return installed_.load(std::memory_order_acquire); }
  bool install() {
    if (!supported())
      return false;
    ensureInstalled();
    return installed_.load(std::memory_order_acquire);
  }
  uint64_t trapHits() const { return trapHits_.load(std::memory_order_relaxed); }
  uint64_t trapsHandled() const { return trapHits(); }

  // Register trap table for a JitImage + Obj; returns opaque token (nullptr if no trap sites).
  Node* registerImage(const JitImage& img, const Obj& o) {
    if (!supported() || !img.base || !o.trapTable.n || !o.text.n)
      return nullptr;
    ensureInstalled();
    std::lock_guard<std::mutex> lk(mu_);
    // Reuse an inactive node when no signal handler is actively walking the list.
    Node* node = nullptr;
    if (inHandler_.load(std::memory_order_acquire) == 0) {
      for (Node* cur = head_.load(std::memory_order_relaxed); cur; cur = cur->next) {
        if (!cur->active.load(std::memory_order_relaxed)) {
          node = cur;
          break;
        }
      }
    }
    bool isNew = (node == nullptr);
    if (isNew)
      node = new Node();
    node->textLo = (uintptr_t)img.L.textVA;
    node->textHi = node->textLo + (uintptr_t)o.text.n;
    node->sites.resize(o.trapTable.n);
    for (uint32_t i = 0; i < o.trapTable.n; i++)
      node->sites[i] = o.trapTable[i];
    bool sorted = true;
    for (uint32_t i = 1; i < node->sites.size(); i++)
      if (node->sites[i].faultOff < node->sites[i - 1].faultOff) {
        sorted = false;
        break;
      }
    if (!sorted)
      std::sort(node->sites.begin(), node->sites.end(),
                [](const TrapSite& a, const TrapSite& b) { return a.faultOff < b.faultOff; });
    node->active.store(true, std::memory_order_release);
    if (isNew) {
      Node* oldHead = head_.load(std::memory_order_relaxed);
      do {
        node->next = oldHead;
      } while (!head_.compare_exchange_weak(oldHead, node, std::memory_order_release, std::memory_order_relaxed));
    }
    return node;
  }

  void unregisterNode(Node* node) {
    if (!node)
      return;
    node->active.store(false, std::memory_order_release);
  }
  void unregisterImage(Handle h) { unregisterNode(h); }

private:
  std::atomic<Node*> head_{nullptr};
  std::atomic<uint32_t> inHandler_{0};
  std::atomic<uint64_t> trapHits_{0};
  std::mutex mu_;
  std::atomic<bool> installed_{false};
#if RIVR_VM_WATCHPAGE_SUPPORTED
  struct sigaction prevSa_ = {};
#endif

  VmTrapRegistry() = default;

  // Async-signal-safe trap lookup: returns handler PC or 0 if not a registered trap site.
  uintptr_t lookupAsyncSafe(uintptr_t pc) noexcept {
    inHandler_.fetch_add(1, std::memory_order_acquire);
    uintptr_t handler = 0;
    for (Node* cur = head_.load(std::memory_order_acquire); cur; cur = cur->next) {
      if (!cur->active.load(std::memory_order_acquire))
        continue;
      if (pc < cur->textLo || pc >= cur->textHi)
        continue;
      uint32_t off = (uint32_t)(pc - cur->textLo);
      size_t lo = 0, hi = cur->sites.size();
      const TrapSite* sites = cur->sites.data();
      while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (sites[mid].faultOff < off)
          lo = mid + 1;
        else
          hi = mid;
      }
      if (lo < cur->sites.size() && sites[lo].faultOff == off) {
        handler = cur->textLo + (uintptr_t)sites[lo].handlerOff;
        trapHits_.fetch_add(1, std::memory_order_relaxed);
        break;
      }
    }
    inHandler_.fetch_sub(1, std::memory_order_release);
    return handler;
  }

#if RIVR_VM_WATCHPAGE_SUPPORTED
  static void sigsegvHandler(int sig, siginfo_t* info, void* uctx) {
    ucontext_t* uc = static_cast<ucontext_t*>(uctx);
#if defined(__x86_64__)
    uintptr_t pc = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
#elif defined(__aarch64__)
    uintptr_t pc = (uintptr_t)uc->uc_mcontext.pc;
#endif
    VmTrapRegistry& reg = instance();
    // Only hardware memory faults (si_code > 0) can come from Op::LoadTrap / Op::StoreTrap;
    // software signals (e.g. re-raised by a chained handler) fall straight through to SIG_DFL.
    if (info && info->si_code > 0) {
      if (uintptr_t handler = reg.lookupAsyncSafe(pc)) {
#if defined(__x86_64__)
        uc->uc_mcontext.gregs[REG_RIP] = (greg_t)handler;
#elif defined(__aarch64__)
        uc->uc_mcontext.pc = (uint64_t)handler;
#endif
        return;
      }
      // Not a registered JIT trap site: chain previous handler (e.g. Wasm guard handler).
      if ((reg.prevSa_.sa_flags & SA_SIGINFO) && reg.prevSa_.sa_sigaction) {
        reg.prevSa_.sa_sigaction(sig, info, uctx);
        return;
      }
      if (reg.prevSa_.sa_handler != SIG_DFL && reg.prevSa_.sa_handler != SIG_IGN && reg.prevSa_.sa_handler) {
        reg.prevSa_.sa_handler(sig);
        return;
      }
    }
    struct sigaction dfl = {};
    dfl.sa_handler = SIG_DFL;
    sigaction(SIGSEGV, &dfl, nullptr);
    raise(SIGSEGV);
  }
#endif

  void ensureInstalled() {
#if RIVR_VM_WATCHPAGE_SUPPORTED
    std::lock_guard<std::mutex> lk(mu_);
    struct sigaction cur = {};
    if (installed_.load(std::memory_order_relaxed) && sigaction(SIGSEGV, nullptr, &cur) == 0 &&
        (cur.sa_flags & SA_SIGINFO) && cur.sa_sigaction == sigsegvHandler)
      return;
    struct sigaction sa = {};
    sa.sa_sigaction = sigsegvHandler;
    sa.sa_flags = SA_SIGINFO | SA_NODEFER;
    sigemptyset(&sa.sa_mask);
    struct sigaction prev = {};
    if (sigaction(SIGSEGV, &sa, &prev) == 0) {
      if (!((prev.sa_flags & SA_SIGINFO) && prev.sa_sigaction == sigsegvHandler))
        prevSa_ = prev;
      installed_.store(true, std::memory_order_release);
    }
#endif
  }
};

// RAII owner for registered trap-table nodes belonging to a VM instance.
class VmTrapScope {
public:
  ~VmTrapScope() { clear(); }
  void registerImage(const JitImage& img, const Obj& o) {
    if (VmTrapRegistry::Node* n = VmTrapRegistry::instance().registerImage(img, o))
      nodes_.push_back(n);
  }
  void clear() {
    for (VmTrapRegistry::Node* n : nodes_)
      VmTrapRegistry::instance().unregisterNode(n);
    nodes_.clear();
  }

private:
  std::vector<VmTrapRegistry::Node*> nodes_;
};

// Single mmap'd guard page: PROT_READ while armed (valid), PROT_NONE when tripped (invalidated).
// Ideal for resettable guards (e.g. GC safepoint polls) and as the backing page of VmWatchEpoch.
class VmWatchPage {
public:
  VmWatchPage() = default;
  VmWatchPage(const VmWatchPage&) = delete;
  VmWatchPage& operator=(const VmWatchPage&) = delete;
  VmWatchPage(VmWatchPage&& o) noexcept : page_(o.page_), pageSize_(o.pageSize_), armed_(o.armed_) {
    o.page_ = nullptr;
    o.pageSize_ = 0;
    o.armed_ = false;
  }
  VmWatchPage& operator=(VmWatchPage&& o) noexcept {
    if (this != &o) {
      release();
      page_ = o.page_;
      pageSize_ = o.pageSize_;
      armed_ = o.armed_;
      o.page_ = nullptr;
      o.pageSize_ = 0;
      o.armed_ = false;
    }
    return *this;
  }
  ~VmWatchPage() { release(); }

  static constexpr bool supported() { return RIVR_VM_WATCHPAGE_SUPPORTED != 0; }

  bool init() {
#if RIVR_VM_WATCHPAGE_SUPPORTED
    if (page_)
      return true;
    long ps = ::sysconf(_SC_PAGESIZE);
    pageSize_ = (ps > 0) ? (size_t)ps : 4096u;
    void* p = ::mmap(nullptr, pageSize_, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED)
      return false;
    page_ = p;
    armed_ = true;
    return true;
#else
    return false;
#endif
  }

  void release() {
#if RIVR_VM_WATCHPAGE_SUPPORTED
    if (page_) {
      ::munmap(page_, pageSize_);
      page_ = nullptr;
      pageSize_ = 0;
      armed_ = false;
    }
#endif
  }

  // Flip page to PROT_NONE: any Op::LoadTrap reading addr() immediately traps to its handler block.
  void trip() {
#if RIVR_VM_WATCHPAGE_SUPPORTED
    if (page_ && armed_) {
      ::mprotect(page_, pageSize_, PROT_NONE);
      armed_ = false;
    }
#endif
  }

  // Restore page to PROT_READ: Op::LoadTrap resumes single-instruction zero-branch execution.
  void arm() {
#if RIVR_VM_WATCHPAGE_SUPPORTED
    if (page_ && !armed_) {
      ::mprotect(page_, pageSize_, PROT_READ);
      armed_ = true;
    }
#endif
  }

  const void* addr() const { return page_; }
  bool isArmed() const { return page_ != nullptr && armed_; }

private:
  void* page_ = nullptr;
  size_t pageSize_ = 0;
  bool armed_ = false;
};

// Monotonic epoch-versioned watchpoint page manager (for prototype / CHA invalidation).
// Every invalidation permanently flips the prior epoch's page to PROT_NONE (so already-compiled
// code from older epochs ALWAYS traps soundly) and allocates a fresh PROT_READ page on demand
// up to a bounded budget (falling back to normal load+cmp+branch on pathological mutation storms).
class VmWatchEpoch {
public:
  static constexpr size_t MAX_RETIRED_PAGES = 32;

  VmWatchEpoch() = default;
  VmWatchEpoch(const VmWatchEpoch&) = delete;
  VmWatchEpoch& operator=(const VmWatchEpoch&) = delete;

  // Returns the current PROT_READ watchpoint address for Op::LoadTrap, or nullptr if unsupported
  // or the retired-page budget is exhausted (caller falls back to normal load+cmp+branch).
  const void* currentAddr() {
    if (!VmWatchPage::supported() || retired_.size() >= MAX_RETIRED_PAGES)
      return nullptr;
    if (!active_.addr()) {
      if (!active_.init())
        return nullptr;
    }
    return active_.isArmed() ? active_.addr() : nullptr;
  }

  // Invalidate current epoch: flips active page to PROT_NONE and retires it until VM destruction.
  void invalidate() {
    epoch_++;
    if (active_.addr()) {
      active_.trip();
      retired_.push_back(std::move(active_));
    }
  }

  uint64_t epoch() const { return epoch_; }
  size_t retiredCount() const { return retired_.size(); }

private:
  VmWatchPage active_;
  std::vector<VmWatchPage> retired_;
  uint64_t epoch_ = 1;
};

// Helper to emit a zero-branch Op::LoadTrap watchpoint guard into IR block `cur`.
// Creates a dedicated cold trampoline block `trapB` that branches to `slowBlock` (safe even when
// `slowBlock` already has predecessors or Phis), or jumps directly if `slowBlock` has no Phis.
inline void vmEmitWatchGuard(IRFunc* f, Block* cur, const void* watchAddr, Block* slowBlock) {
  Block* trapB = slowBlock;
  bool needTramp = false;
  for (Inst* i : slowBlock->insts)
    if (!i->dead && i->op == Op::Phi) {
      needTramp = true;
      break;
    }
  if (needTramp) {
    trapB = f->newBlock(nullptr);
    trapB->isDeopt = true;
    irEmitBr(f, trapB, slowBlock, IRFunc::zeroLoc);
  }
  Inst* addrC = f->emitConstEnd(cur, (i64)(uintptr_t)watchAddr, IT_W);
  Inst* ld = f->emitEnd(cur, Op::LoadTrap, IT_W, IRFunc::zeroLoc, addrC);
  ld->size = 4;
  ld->tgt[0] = trapB;
}
