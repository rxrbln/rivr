// rivr - shared vrtl, CMS, IA-32 EL & FX!32 JIT primitives for example VMs
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include "codegen/jit.h"
#include "codegen/target.h"
#include "comp/abi.h"
#include "comp/compile.h"
#include "comp/diag.h"
#include "comp/ir.h"
#include "vm_jit.h"
#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#if defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__))
#define VM_HAS_TRAP_SIGNALS 1
#include <signal.h>
#include <ucontext.h>
#else
#define VM_HAS_TRAP_SIGNALS 0
#endif

// --- 1. Reusable Obj Reset, VmCompileCache & jitCompileFunc Wrapper ---

inline void vmResetObj(Obj& o) {
  o.text.clear();
  o.literalWords.clear();
  o.relocs.clear();
  o.farWait.clear();
  o.farSeen = 0;
  o.dataRelocs.clear();
  o.funcs.clear();
  o.imports.clear();
  o.iatSlot.clear();
  o.importArgs.clear();
  o.startOff = 0;
  o.startSize = 0;
  o.textAlign = 64;
  o.startCfi.clear();
  o.rodata.clear();
  o.data.clear();
  o.relro.clear();
  o.tdata.clear();
  o.tlvs.clear();
  o.bss = 0;
  o.tbss = 0;
  o.tlsAlign = 1;
  o.initArray = o.finiArray = o.dllMain = o.initFn = -1;
  o.dataSec.clear();
  o.dataOff.clear();
  o.dataSize.clear();
  o.dataExport.clear();
  o.dataHidden.clear();
  o.dataTls.clear();
  o.dataName.clear();
  o.dataSection.clear();
  o.lines.clear();
  o.safepoints.clear();
  o.safepointLocs.clear();
  o.patchSites.clear();
  o.trapTable.clear();
  o.fdesc.clear();
  o.importWords = false;
  o.got = -1;
  o.usedAlign = 4;
  o.padByte = 0;
  o.shrinks = false;
  o.nearGp = false;
  o.nearOff = 0;
  o.gpVA = 0;
  o.tdataVA = 0;
  o.tlsMemsz = 0;
  o.ehSyms = -1;
  o.emitEhFrame = false;
  o.ir = nullptr;
  o.funcSections = false;
  o.dataSections = false;
}

struct VmCallSigKey {
  static constexpr u32 kMaxParams = 12;
  u8 cc = 0;
  u8 retTy = IT_VOID;
  u8 nParams = 0;
  u8 params[kMaxParams] = {};

  bool operator==(const VmCallSigKey& o) const {
    if (cc != o.cc || retTy != o.retTy || nParams != o.nParams)
      return false;
    return nParams == 0 || std::memcmp(params, o.params, nParams) == 0;
  }
};

struct VmCallSigKeyHash {
  size_t operator()(const VmCallSigKey& k) const {
    u64 h = ((u64)k.cc << 16) ^ ((u64)k.retTy << 8) ^ (u64)k.nParams;
    for (u32 i = 0; i < k.nParams; i++)
      h = (h * 1099511628211ull) ^ k.params[i];
    return (size_t)h;
  }
};

// Per-worker / per-VM reusable compile cache (inspired by vrtl's compile context reuse):
// avoids repeated Target construction, Obj buffer churn, AbiSig recomputation, and symbol lookup rebuilds.
struct VmCompileCache {
  std::unique_ptr<Target> target;
  Obj obj;
  Vec<JitSym> hostSyms;
  std::unordered_map<std::string_view, u32> hostSymMap;
  std::unordered_map<VmCallSigKey, CallSig, VmCallSigKeyHash> sigCache;
  bool allowWide = true;

  Target* ensureTarget(bool wide = true) {
    if (!target || allowWide != wide) {
      allowWide = wide;
      target = vmMakeHostTarget(wide);
      sigCache.clear();
    }
    return target.get();
  }

  void addHostSym(const char* name, void* addr, bool fixed = true) {
    if (!name || !addr)
      return;
    std::string_view sv(name);
    if (auto it = hostSymMap.find(sv); it != hostSymMap.end()) {
      hostSyms[it->second].addr = addr;
      hostSyms[it->second].fixed = fixed;
      return;
    }
    u32 idx = hostSyms.n;
    hostSyms.push(JitSym{name, addr, fixed});
    hostSymMap.emplace(sv, idx);
  }

  void clearHostSyms() {
    hostSyms.clear();
    hostSymMap.clear();
  }

  // Intern a CallSig into M.sigs using cached AbiSig layout when nParams <= kMaxParams.
  u32 internSig(IRModule& M, u8 retTy, const u8* paramTys, u32 nParams, u8 cc = 0) {
    auto buildSig = [&](CallSig& out) {
      auto makeArg = [&](u8 ty) {
        AbiArg a;
        a.ty = ty;
        a.size = ty == IT_F32 ? 4u : (ty == IT_F64 || ty == IT_I64 ? 8u : (M.wordBits / 8u));
        return a;
      };
      Vec<AbiArg> ps;
      ps.reserve(nParams);
      for (u32 i = 0; i < nParams; i++)
        ps.push(makeArg(paramTys[i]));
      AbiArg ret;
      if (retTy != IT_VOID)
        ret = makeArg(retTy);
      AbiSig abi;
      abiSignature(M, ps, ret, abi, false, cc);
      out.locs = std::move(abi.locs);
      out.rets = std::move(abi.rets);
      out.locFirst = std::move(abi.locFirst);
      out.retTy.clear();
      if (retTy != IT_VOID)
        out.retTy.push(retTy);
      out.argStack = abi.argStack;
      out.pop = abi.pop;
      out.cc = cc;
    };

    const CallSig* src = nullptr;
    CallSig local;
    if (nParams <= VmCallSigKey::kMaxParams) {
      VmCallSigKey key;
      key.cc = cc ? cc : M.cc;
      key.retTy = retTy;
      key.nParams = (u8)nParams;
      if (nParams)
        std::memcpy(key.params, paramTys, nParams);
      auto it = sigCache.find(key);
      if (it == sigCache.end()) {
        CallSig built;
        buildSig(built);
        it = sigCache.emplace(key, std::move(built)).first;
      }
      src = &it->second;
    } else {
      buildSig(local);
      src = &local;
    }
    for (u32 i = 0; i < M.sigs.n; i++)
      if (sameCallSig(M.sigs[i], *src))
        return i;
    CallSig& dst = M.sigs.add();
    copyCallSig(dst, *src);
    return M.sigs.n - 1;
  }
};

inline IRFunc* vmFindSingleDefinedFunc(const IRModule& M) {
  IRFunc* found = nullptr;
  for (u32 i = 0; i < M.funcs.n; i++) {
    IRFunc* f = M.funcs[i];
    if (f && f->blocks.n) {
      if (found)
        return nullptr;
      found = f;
    }
  }
  return found;
}

[[gnu::noinline]] inline bool vmJitLoadImageTrapped(JitImage& img, Obj& o, Target& T, const Vec<JitSym>* syms,
                                                    JitCodeCache* codeCache, StrBuf* err) {
  resetDiagErrors();
  jmp_buf jb;
  setFatalTrap(&jb, err);
  bool ok = false;
  if (setjmp(jb) == 0) {
    img.load(o, T, false, nullptr, syms, codeCache);
    ok = true;
  }
  clearFatalTrap();
  return ok;
}

// Fast single-function JIT compilation directly via jitCompileFunc() into a JitCodeCache / JitImage.
// optLevel: -2 = tierFast (Tier-1 SSA + fast linear scan), -1 = baseline, 0 = -O0, 1 = jitFast, 2 = -O2.
inline bool vmCompileSingleFunc(VmCompileCache& cc, IRModule& M, IRFunc* f, JitImage& img, int optLevel,
                                const Vec<JitSym>* hostSyms, JitCodeCache* codeCache, Obj* outObj = nullptr,
                                bool strictFp = false, bool allowWide = true, StrBuf* err = nullptr) {
  if (!f || !f->blocks.n)
    return false;
  Target* T = cc.ensureTarget(allowWide);
  if (!T)
    return false;
  if (strictFp)
    f->contract = 0;
  Obj& o = outObj ? *outObj : cc.obj;
  vmResetObj(o);
  if (!jitCompileFunc(M, f, *T, o, optLevel))
    return false;
  const Vec<JitSym>* syms = hostSyms ? hostSyms : (cc.hostSyms.n ? &cc.hostSyms : nullptr);
  bool ok = vmJitLoadImageTrapped(img, o, *T, syms, codeCache, err);
  o.ir = nullptr;
  return ok;
}

// --- 2. Hot / Cold JitCodeCache Arena Separation (IA-32 EL §3.1 / vrtl CodeArena) ---

struct VmCodeArenas {
  JitCodeCache hot;   // T2/T3 hot compiled functions (dense in I-cache & iTLB)
  JitCodeCache cold;  // T1/baseline code, trampolines, Wasm bridges, cold helpers

  VmCodeArenas() {
    hot.chunkBytes = 4ull << 20;
    cold.chunkBytes = 1ull << 20;
  }

  JitCodeCache* forTier(u8 tier) { return tier >= 2 ? &hot : &cold; }
  JitCodeCache* forOpt(const CompileOptions& opt) {
    return (opt.optLevel >= 2 && !opt.tierFast && !opt.baseline) ? &hot : &cold;
  }
};

// --- 3. Lock-Free Async-Signal-Safe VmTrapRegistry (Op::LoadTrap / Op::StoreTrap) ---

class VmTrapRegistry {
public:
  struct Node {
    u64 lo = 0;
    u64 hi = 0;
    const JitImage* img = nullptr;
    Obj trapObj;  // holds sorted trapTable copy so lookupTrap() never dangles
    std::atomic<Node*> next{nullptr};
  };
  using Handle = Node*;

  static constexpr bool supported() { return VM_HAS_TRAP_SIGNALS != 0; }

  static VmTrapRegistry& instance() {
    static VmTrapRegistry reg;
    return reg;
  }

  bool active() const { return installed_.load(std::memory_order_acquire); }
  u64 trapsHandled() const { return trapsHandled_.load(std::memory_order_relaxed); }

  bool install() {
#if VM_HAS_TRAP_SIGNALS
    if (installed_.load(std::memory_order_acquire))
      return true;
    std::lock_guard<std::mutex> lk(mu_);
    if (installed_.load(std::memory_order_relaxed))
      return true;
    struct sigaction sa{};
    sa.sa_sigaction = &VmTrapRegistry::signalHandler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_SIGINFO;
    if (sigaction(SIGSEGV, &sa, &prevAction_) != 0)
      return false;
    installed_.store(true, std::memory_order_release);
    return true;
#else
    return false;
#endif
  }

  Handle registerImage(const JitImage& img, const Obj& o) {
#if VM_HAS_TRAP_SIGNALS
    if (!img.base || !o.trapTable.n || !installed_.load(std::memory_order_acquire))
      return nullptr;
    Node* n = new Node();
    n->lo = img.L.textVA;
    n->hi = img.L.textVA + img.size;
    n->img = &img;
    n->trapObj.trapTable.reserve(o.trapTable.n);
    for (u32 i = 0; i < o.trapTable.n; i++)
      n->trapObj.trapTable.push(o.trapTable[i]);
    std::lock_guard<std::mutex> lk(mu_);
    reclaimRetiredLocked();
    n->next.store(head_.load(std::memory_order_relaxed), std::memory_order_relaxed);
    head_.store(n, std::memory_order_release);
    return n;
#else
    (void)img;
    (void)o;
    return nullptr;
#endif
  }

  void unregisterImage(Handle h) {
#if VM_HAS_TRAP_SIGNALS
    if (!h)
      return;
    std::lock_guard<std::mutex> lk(mu_);
    Node* cur = head_.load(std::memory_order_relaxed);
    Node* prev = nullptr;
    while (cur && cur != h) {
      prev = cur;
      cur = cur->next.load(std::memory_order_relaxed);
    }
    if (cur == h) {
      Node* nxt = cur->next.load(std::memory_order_relaxed);
      if (prev)
        prev->next.store(nxt, std::memory_order_release);
      else
        head_.store(nxt, std::memory_order_release);
      std::atomic_thread_fence(std::memory_order_seq_cst);
      if (inHandler_.load(std::memory_order_seq_cst) == 0)
        delete cur;
      else
        retired_.push_back(cur);
    }
    reclaimRetiredLocked();
#else
    (void)h;
#endif
  }

private:
  VmTrapRegistry() = default;

  void reclaimRetiredLocked() {
    if (retired_.empty())
      return;
    std::atomic_thread_fence(std::memory_order_seq_cst);
    if (inHandler_.load(std::memory_order_seq_cst) == 0) {
      for (Node* n : retired_)
        delete n;
      retired_.clear();
    }
  }

#if VM_HAS_TRAP_SIGNALS
  static void signalHandler(int sig, siginfo_t* si, void* uctx) {
    VmTrapRegistry& reg = instance();
    reg.inHandler_.fetch_add(1, std::memory_order_seq_cst);
    ucontext_t* uc = static_cast<ucontext_t*>(uctx);
#if defined(__x86_64__)
    u64 pc = (u64)uc->uc_mcontext.gregs[REG_RIP];
#elif defined(__aarch64__)
    u64 pc = (u64)uc->uc_mcontext.pc;
#endif
    bool handled = false;
    for (Node* n = reg.head_.load(std::memory_order_acquire); n; n = n->next.load(std::memory_order_acquire)) {
      if (pc >= n->lo && pc < n->hi) {
        if (const TrapSite* ts = n->img->lookupTrap(n->trapObj, (const void*)(uintptr_t)pc)) {
          u64 handlerPc = n->img->L.textVA + ts->handlerOff;
#if defined(__x86_64__)
          uc->uc_mcontext.gregs[REG_RIP] = (greg_t)handlerPc;
#elif defined(__aarch64__)
          uc->uc_mcontext.pc = (uint64_t)handlerPc;
#endif
          reg.trapsHandled_.fetch_add(1, std::memory_order_relaxed);
          handled = true;
          break;
        }
      }
    }
    reg.inHandler_.fetch_sub(1, std::memory_order_release);
    if (handled)
      return;
    if ((reg.prevAction_.sa_flags & SA_SIGINFO) && reg.prevAction_.sa_sigaction) {
      reg.prevAction_.sa_sigaction(sig, si, uctx);
      return;
    }
    if (reg.prevAction_.sa_handler != SIG_DFL && reg.prevAction_.sa_handler != SIG_IGN && reg.prevAction_.sa_handler) {
      reg.prevAction_.sa_handler(sig);
      return;
    }
    struct sigaction dfl{};
    dfl.sa_handler = SIG_DFL;
    sigemptyset(&dfl.sa_mask);
    sigaction(SIGSEGV, &dfl, nullptr);
  }
  struct sigaction prevAction_{};
#endif

  std::mutex mu_;
  std::atomic<bool> installed_{false};
  std::atomic<u32> inHandler_{0};
  std::atomic<Node*> head_{nullptr};
  std::atomic<u64> trapsHandled_{0};
  std::vector<Node*> retired_;
};

// RAII owner for a VmTrapRegistry registration.
struct VmTrapHandle {
  VmTrapRegistry::Handle h = nullptr;

  VmTrapHandle() = default;
  explicit VmTrapHandle(VmTrapRegistry::Handle handle) : h(handle) {}
  VmTrapHandle(const VmTrapHandle&) = delete;
  VmTrapHandle& operator=(const VmTrapHandle&) = delete;
  VmTrapHandle(VmTrapHandle&& o) noexcept : h(o.h) { o.h = nullptr; }
  VmTrapHandle& operator=(VmTrapHandle&& o) noexcept {
    if (this != &o) {
      reset();
      h = o.h;
      o.h = nullptr;
    }
    return *this;
  }
  ~VmTrapHandle() { reset(); }

  void reset() {
    if (h) {
      VmTrapRegistry::instance().unregisterImage(h);
      h = nullptr;
    }
  }
  void registerFrom(const JitImage& img, const Obj& o) {
    reset();
    h = VmTrapRegistry::instance().registerImage(img, o);
  }
};

// IR helpers for Op::LoadTrap / Op::StoreTrap (zero-branch implicit null/guard checks).
inline Inst* vmEmitLoadTrap(IRFunc* f, Block* b, Inst* addr, Block* trapB, u8 ty = IT_W, u8 tc = TC_ANY, u8 sz = 8,
                            bool sgn = false) {
  Inst* i = f->emitEnd(b, Op::LoadTrap, ty, IRFunc::zeroLoc, addr);
  i->size = sz;
  i->sign = sgn;
  i->tc = tc;
  i->tgt[0] = trapB;
  f->hasTraps = true;
  return i;
}

inline Inst* vmEmitStoreTrap(IRFunc* f, Block* b, Inst* addr, Inst* val, Block* trapB, u8 tc = TC_ANY, u8 sz = 8) {
  Inst* i = f->emitEnd(b, Op::StoreTrap, IT_VOID, IRFunc::zeroLoc, addr, val);
  i->size = sz;
  i->tc = tc;
  i->tgt[0] = trapB;
  f->hasTraps = true;
  return i;
}

// --- 4. Op::PatchJmp (jitPatchBranch), CMS Fault-Counted Speculation & CC_JIT Helpers ---

struct VmPatchSite {
  void* rwSite = nullptr;
  const void* rxSite = nullptr;
  u64 imgLo = 0;
  u64 imgHi = 0;
  u32 tag = 0;
};

class VmPatchSiteRegistry {
public:
  void registerImage(const JitImage& img, const Obj& o) {
    if (!img.base || !o.patchSites.n)
      return;
    u64 lo = img.L.textVA;
    u64 hi = img.L.textVA + img.size;
    for (u32 i = 0; i < o.patchSites.n; i++) {
      const PatchSite& ps = o.patchSites[i];
      const void* rx = (const void*)(uintptr_t)(lo + ps.codeOff);
      void* rw = img.rwAddr(rx);
      sites_.push_back(VmPatchSite{rw, rx, lo, hi, ps.tag});
    }
  }

  void unregisterImage(const JitImage& img) {
    if (!img.base || sites_.empty())
      return;
    u64 lo = img.L.textVA;
    u64 hi = img.L.textVA + img.size;
    size_t w = 0;
    for (size_t i = 0; i < sites_.size(); i++)
      if (sites_[i].imgLo != lo || sites_[i].imgHi != hi)
        sites_[w++] = sites_[i];
    sites_.resize(w);
  }

  u32 patchTag(u32 tag, const void* rxTarget) {
    if (!rxTarget)
      return 0;
    u32 n = 0;
    for (const VmPatchSite& s : sites_)
      if (s.tag == tag && jitPatchBranch(s.rwSite, s.rxSite, rxTarget))
        n++;
    patchedCount_ += n;
    return n;
  }

  size_t siteCount() const { return sites_.size(); }
  u64 patchedCount() const { return patchedCount_; }
  void clear() { sites_.clear(); }

private:
  std::vector<VmPatchSite> sites_;
  u64 patchedCount_ = 0;
};

// Transmeta CMS-style fault-counted adaptive fallback tracker:
// disables speculation on individual sites once they accumulate >= maxFaults deopts/invalidations.
struct VmSpecSiteTracker {
  static constexpr u32 kDefaultMaxFaults = 3;
  u32 maxFaults = kDefaultMaxFaults;
  std::unordered_map<u64, u32> faults;
  std::unordered_set<u64> disabled;

  static u64 makeSiteKey(const void* fnPtr, u32 pc) {
    u64 a = (u64)(uintptr_t)fnPtr;
    return (a * 11400714819323198485ull) ^ ((u64)pc * 2654435761ull);
  }

  bool canSpeculate(u64 siteKey) const { return disabled.find(siteKey) == disabled.end(); }

  // Returns true on the exact fault that crosses maxFaults and disables speculation.
  bool recordFault(u64 siteKey) {
    if (disabled.count(siteKey))
      return false;
    u32 c = ++faults[siteKey];
    if (c >= maxFaults) {
      disabled.insert(siteKey);
      return true;
    }
    return false;
  }

  u32 faultCount(u64 siteKey) const {
    auto it = faults.find(siteKey);
    return it != faults.end() ? it->second : 0;
  }

  size_t disabledCount() const { return disabled.size(); }

  void reset() {
    faults.clear();
    disabled.clear();
  }
};

// Compile a zero-frame patchable direct-dispatch stub using Op::PatchJmp + CALL_TAIL.
// Initially jumps via Op::PatchJmp (tag) to fallbackFn; callers can atomically redirect
// it via VmPatchSiteRegistry::patchTag(tag, fastTargetFn) using jitPatchBranch().
inline void* vmBuildPatchStub(VmCompileCache& cc, JitCodeCache* codeCache, VmPatchSiteRegistry& patchReg,
                              JitImage& outImg, Obj& outObj, u32 tag, u8 retTy, const u8* paramTys, u32 nParams,
                              void* fallbackFn, void* initialFastFn = nullptr) {
  Target* T = cc.ensureTarget(true);
  if (!T || !fallbackFn)
    return nullptr;
  IRModule M;
  vmInitModule(M, *T);
  Vec<JitSym> syms;
  syms.push(JitSym{"_patch_fb", fallbackFn, true});
  IRFunc* fb = vmAddIRFunc(M, "_patch_fb", retTy, {}, false);
  for (u32 i = 0; i < nParams; i++)
    fb->paramTy.push(paramTys[i]);
  fb->nparams = fb->paramTy.n;
  fb->nothrow = true;

  IRFunc* stub = vmAddIRFunc(M, "_patch_stub", retTy, {}, true);
  for (u32 i = 0; i < nParams; i++)
    stub->paramTy.push(paramTys[i]);
  stub->nparams = stub->paramTy.n;
  stub->nothrow = true;

  Block* entry = stub->newBlock(nullptr);
  Block* fbBlk = stub->newBlock(nullptr);
  std::vector<Inst*> args;
  args.reserve(nParams);
  for (u32 i = 0; i < nParams; i++) {
    Inst* a = stub->emitEnd(entry, Op::Arg, paramTys[i]);
    a->imm = i;
    args.push_back(a);
  }
  irEmitPatchJmp(stub, entry, fbBlk, tag);
  Inst* c = stub->emitEnd(fbBlk, Op::Call, retTy);
  c->imm = fb->index;
  c->aux |= CALL_TAIL;
  for (Inst* a : args)
    addArg(c, a);
  if (retTy != IT_VOID)
    stub->emitEnd(fbBlk, Op::Ret, IT_VOID, IRFunc::zeroLoc, c);
  else
    stub->emitEnd(fbBlk, Op::Ret, IT_VOID);

  if (!vmCompileSingleFunc(cc, M, stub, outImg, 1, &syms, codeCache, &outObj, false, true))
    return nullptr;
  void* entryPtr = outImg.lookup(outObj, "_patch_stub");
  if (!entryPtr || outObj.patchSites.n != 1 || outObj.patchSites[0].codeOff > 4)
    return nullptr;
  patchReg.registerImage(outImg, outObj);
  if (initialFastFn)
    patchReg.patchTag(tag, initialFastFn);
  return entryPtr;
}

// Enable CC_JIT calling convention on internal non-exported JIT-to-JIT functions where host ABI supports it.
inline bool vmEnableJitCC(const IRModule& M, IRFunc* f) {
  if (!f || f->exported)
    return false;
  if (M.cc == CC_SYSV_X64 || M.cc == CC_AAPCS64) {
    f->abi.cc = CC_JIT;
    return true;
  }
  return false;
}
