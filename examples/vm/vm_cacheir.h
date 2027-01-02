// rivr - shared Mini-CacheIR feedback snapshots, off-thread lowering, deopt hysteresis & PEA helpers
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include "vm_jit.h"
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>

// --- 1. Compact, Immutable, POD-Friendly Mini-CacheIR Feedback Snapshot ---
// Captured on the mutator thread in microseconds before handing off bytecode-to-IR lowering
// to a VmAsyncJit worker thread (SpiderMonkey Warp / V8 FeedbackVector architecture).

enum VmCachePropKind : u8 {
  VM_CPK_NONE = 0,
  VM_CPK_OWN = 1,
  VM_CPK_PROTO = 2,
  VM_CPK_TRANS = 3,
  VM_CPK_GETTER = 4,
  VM_CPK_SETTER = 5,
  VM_CPK_FUNC_OWN = 6,
  VM_CPK_STR = 7,
  VM_CPK_MISSING = 8,
};

enum VmCachePropEntryFlags : u8 {
  VM_CPE_IS_NUM = 1u << 0,
  VM_CPE_IS_BOOL = 1u << 1,
  VM_CPE_HAS_META = 1u << 2,
  VM_CPE_NON_NUM_OK = 1u << 3,
};

enum VmCacheSiteFlags : u8 {
  VM_CSF_SAW_SLOW = 1u << 0,
  VM_CSF_NO_DEOPT = 1u << 1,
  VM_CSF_OF_ARRAYS = 1u << 2,
  VM_CSF_IS_METHOD = 1u << 3,
  VM_CSF_HAS_MULT_ARG = 1u << 4,
  VM_CSF_IS_TAIL = 1u << 5,
  VM_CSF_SAW_DEOPT = 1u << 6,
};

enum VmCacheElemFlags : u8 {
  VM_CEF_SAW_OOB = 1u << 0,
  VM_CEF_SAW_APPEND = 1u << 1,
  VM_CEF_SAW_SPARSE = 1u << 2,
  VM_CEF_SAW_NON_INT = 1u << 3,
  VM_CEF_SAW_NON_NUM = 1u << 4,
  VM_CEF_SAW_I32 = 1u << 5,
  VM_CEF_SAW_BOXED = 1u << 6,
  VM_CEF_SAW_OTHER = 1u << 7,
};

enum VmCacheCallTargetFlags : u8 {
  VM_CTF_FIXED = 1u << 0,
  VM_CTF_HAS_LOOPS = 1u << 1,
  VM_CTF_NO_GC = 1u << 2,
  VM_CTF_SINGLE_RET = 1u << 3,
  VM_CTF_SELF_REC = 1u << 4,
  VM_CTF_HAS_TRY = 1u << 5,
  VM_CTF_TRIAL_INLINE = 1u << 6,
};

enum VmCacheShapeFlags : u8 {
  VM_CSH_HAS_NON_NUM = 1u << 0,
  VM_CSH_HAS_META = 1u << 1,
  VM_CSH_IS_PROTO = 1u << 2,
  VM_CSH_HAS_SLOW_SET = 1u << 3,
};

struct VmCachePropEntry {
  u32 shapeId = 0;
  u32 newShapeId = 0;
  u32 slot = 0;
  u32 epoch = 0;
  u64 holder = 0;
  u64 cachedVal = 0;
  u8 kind = VM_CPK_NONE;
  u8 flags = 0;
  u16 reserved = 0;
};
static_assert(std::is_trivially_copyable_v<VmCachePropEntry>, "VmCachePropEntry must be trivially copyable");

struct VmCachePropSite {
  u32 siteId = 0;
  u32 propId = 0;
  u32 entryOffset = 0;
  u8 polyCount = 0;
  u8 megamorphic = 0;
  u8 flags = 0;
  u8 reserved = 0;
};
static_assert(std::is_trivially_copyable_v<VmCachePropSite>, "VmCachePropSite must be trivially copyable");

struct VmCacheElemSite {
  u32 siteId = 0;
  u32 elemObjSid = 0;
  u8 kind = 0;
  u8 valKind = 0;
  u8 flags = 0;
  u8 megamorphic = 0;
};
static_assert(std::is_trivially_copyable_v<VmCacheElemSite>, "VmCacheElemSite must be trivially copyable");

struct VmCacheCallTarget {
  u64 calleeVal = 0;
  u64 calleeProto = 0;
  u64 jitEntry = 0;
  u64 jitFast = 0;
  u32 nparams = 0;
  u32 codeSize = 0;
  u8 flags = 0;
  u8 reserved[3] = {};
};
static_assert(std::is_trivially_copyable_v<VmCacheCallTarget>, "VmCacheCallTarget must be trivially copyable");

struct VmCacheCallSite {
  u32 siteId = 0;
  u32 targetOffset = 0;
  u16 nwant = 1;
  u8 polyCount = 0;
  u8 megamorphic = 0;
  u8 flags = 0;
  u8 reserved[3] = {};
};
static_assert(std::is_trivially_copyable_v<VmCacheCallSite>, "VmCacheCallSite must be trivially copyable");

struct VmCacheShapeSnap {
  u32 shapeId = 0;
  u32 nslots = 0;
  u64 numSlotsMask = 0;
  u64 nonNumMask = 0;
  u64 nonBoolMask = 0;
  u32 propOffset = 0;
  u32 propCount = 0;
  u8 flags = 0;
  u8 reserved[3] = {};
};
static_assert(std::is_trivially_copyable_v<VmCacheShapeSnap>, "VmCacheShapeSnap must be trivially copyable");

struct VmCacheShapeProp {
  u32 propId = 0;
  u32 slot = 0;
};
static_assert(std::is_trivially_copyable_v<VmCacheShapeProp>, "VmCacheShapeProp must be trivially copyable");

struct VmCacheIR {
  u64 protoHandle = 0;
  u64 epoch = 0;
  u64 numSlotEpoch = 0;
  u32 protoEpoch = 0;
  u32 icGen = 0;
  u32 deoptCount = 0;
  u32 callCount = 0;
  std::vector<VmCachePropSite> propSites;
  std::vector<VmCachePropEntry> propEntries;
  std::vector<VmCacheElemSite> elemSites;
  std::vector<VmCacheCallSite> callSites;
  std::vector<VmCacheCallTarget> callTargets;
  std::vector<VmCacheShapeSnap> shapes;
  std::vector<VmCacheShapeProp> shapeProps;

  u32 beginPropSite(u32 siteId, u32 propId, u8 polyCount, bool megamorphic, u8 flags = 0) {
    u32 idx = (u32)propSites.size();
    propSites.push_back(VmCachePropSite{siteId, propId, (u32)propEntries.size(), polyCount, (u8)(megamorphic ? 1u : 0u), flags, 0});
    return idx;
  }
  void addPropEntry(const VmCachePropEntry& e) { propEntries.push_back(e); }

  void addElemSite(const VmCacheElemSite& s) { elemSites.push_back(s); }

  u32 beginCallSite(u32 siteId, u16 nwant, u8 polyCount, bool megamorphic, u8 flags = 0) {
    u32 idx = (u32)callSites.size();
    callSites.push_back(VmCacheCallSite{siteId, (u32)callTargets.size(), nwant, polyCount, (u8)(megamorphic ? 1u : 0u), flags, {}});
    return idx;
  }
  void addCallTarget(const VmCacheCallTarget& t) { callTargets.push_back(t); }

  const VmCachePropEntry* propEntry(const VmCachePropSite& s, u8 i) const {
    if (i >= s.polyCount || (size_t)s.entryOffset + i >= propEntries.size())
      return nullptr;
    return &propEntries[(size_t)s.entryOffset + i];
  }
  const VmCacheCallTarget* callTarget(const VmCacheCallSite& s, u8 i) const {
    if (i >= s.polyCount || (size_t)s.targetOffset + i >= callTargets.size())
      return nullptr;
    return &callTargets[(size_t)s.targetOffset + i];
  }

  const VmCacheShapeSnap* findShape(u32 sid) const {
    for (const VmCacheShapeSnap& sh : shapes)
      if (sh.shapeId == sid)
        return &sh;
    return nullptr;
  }
  u32 findShapeSlot(u32 sid, u32 propId) const {
    const VmCacheShapeSnap* sh = findShape(sid);
    if (!sh)
      return UINT32_MAX;
    for (u32 i = 0; i < sh->propCount; i++) {
      const VmCacheShapeProp& sp = shapeProps[(size_t)sh->propOffset + i];
      if (sp.propId == propId)
        return sp.slot;
    }
    return UINT32_MAX;
  }
  void addShape(u32 sid, u32 nslots, u8 flags, u64 numSlotsMask = 0, u64 nonNumMask = 0, u64 nonBoolMask = 0,
                const VmCacheShapeProp* props = nullptr, u32 nprops = 0) {
    if (findShape(sid))
      return;
    u32 off = (u32)shapeProps.size();
    for (u32 i = 0; i < nprops; i++)
      shapeProps.push_back(props[i]);
    shapes.push_back(VmCacheShapeSnap{sid, nslots, numSlotsMask, nonNumMask, nonBoolMask, off, nprops, flags, {}});
  }
  void clear() {
    propSites.clear();
    propEntries.clear();
    elemSites.clear();
    callSites.clear();
    callTargets.clear();
    shapes.clear();
    shapeProps.clear();
  }
};

// --- 2. Thread-Safe Off-Thread Bytecode-to-IR Lowering Job ---
struct VmAsyncLowerJob {
  u64 tag = 0;
  u64 epoch = 0;
  u64 heat = 0;
  u8 tier = 2;
  u8 prio = 0;
  CompileOptions opt;
  VmCacheIR feedback;
  std::vector<VmCacheIR> batchFeedback;
  std::shared_ptr<void> snapshot;
  std::shared_ptr<void> user;
  void (*compiled)(const IRModule& M, Obj& o, void* user) = nullptr;
  std::function<bool(const Target& T, const VmAsyncLowerJob& lj, VmAsyncJob& outJob)> lowerFn;
};

inline bool vmEnqueueAsyncLower(VmAsyncJit& pool, std::unique_ptr<VmAsyncLowerJob> ljob,
                                std::atomic<u64>* offThreadLowered = nullptr) {
  if (!pool.enabled || !ljob || !ljob->lowerFn)
    return false;
  auto job = std::make_unique<VmAsyncJob>();
  job->tag = ljob->tag;
  job->epoch = ljob->epoch;
  job->heat = ljob->heat;
  job->tier = ljob->tier;
  job->prio = ljob->prio;
  job->opt = std::move(ljob->opt);
  job->user = ljob->user;
  job->compiled = ljob->compiled;
  std::shared_ptr<VmAsyncLowerJob> sharedJob(std::move(ljob));
  job->lower = [sharedJob = std::move(sharedJob), offThreadLowered](const Target& T, VmAsyncJob& out) -> bool {
    out.M = std::make_unique<IRModule>();
    vmInitModule(*out.M, T);
    if (!sharedJob->lowerFn(T, *sharedJob, out))
      return false;
    if (offThreadLowered)
      offThreadLowered->fetch_add(1, std::memory_order_relaxed);
    return true;
  };
  return pool.enqueue(std::move(job));
}

// --- 3. Deopt-to-Baseline Hysteresis State (V8 / SpiderMonkey) ---
struct VmDeoptState {
  u32 lastPc = UINT32_MAX;
  u16 deoptCount = 0;
  u8 burstCount = 0;
  u8 cascadeCount = 0;
  u64 baselineEpoch = 0;

  void resetForTierUp() {
    burstCount = 0;
    lastPc = UINT32_MAX;
  }
  void recordDeopt(u32 pc) {
    if (deoptCount < UINT16_MAX)
      deoptCount++;
    if (pc == lastPc) {
      if (burstCount < 255u)
        burstCount++;
    } else {
      lastPc = pc;
      burstCount = 1u;
    }
  }
  bool shouldDropToBaseline(bool hasBaseline, u64 curInvalidEpoch) const {
    return hasBaseline && baselineEpoch == curInvalidEpoch && baselineEpoch != 0;
  }
  // Suppress immediate caller-batch recompile storms on first miss; only cascade after hysteresis.
  bool shouldCascadeCallers(u32 minDeopts = 3u, u8 maxCascades = 2u) const {
    if (cascadeCount >= maxCascades)
      return false;
    return deoptCount >= minDeopts || (deoptCount >= 2u && burstCount >= 2u);
  }
  void noteCascade() {
    if (cascadeCount < 255u)
      cascadeCount++;
  }
};

// --- 4. Guarded 2-Way Polymorphic Trial Inlining Selector ---
struct VmPolyTrialBudget {
  u32 pairsSelected = 0;
  u32 totalCodeOps = 0;
  u32 maxPairs = 6u;
  u32 maxPairOps = 128u;
  u32 maxSingleOps = 72u;
  u32 maxTotalOps = 320u;

  bool acceptPair(u32 size0, bool loops0, bool selfRec0, bool bad0, u32 nparams0,
                  u32 size1, bool loops1, bool selfRec1, bool bad1, u32 nparams1) {
    if (pairsSelected >= maxPairs)
      return false;
    if (loops0 || loops1 || selfRec0 || selfRec1 || bad0 || bad1)
      return false;
    if (nparams0 > 6u || nparams1 > 6u)
      return false;
    if (size0 == 0 || size1 == 0 || size0 > maxSingleOps || size1 > maxSingleOps)
      return false;
    u32 pairOps = size0 + size1;
    if (pairOps > maxPairOps || totalCodeOps + pairOps > maxTotalOps)
      return false;
    pairsSelected++;
    totalCodeOps += pairOps;
    return true;
  }
};

// --- 5. Post-Inlining Partial Escape Analysis / Cold-Branch Sinking Planner ---
struct VmPeaSinkPlan {
  static constexpr u32 kMaxColdSinks = 4u;

  // Verify that all sink PCs for a virtual object group are at same or outer loop nesting
  // (never sinking an allocation INTO a deeper inner loop) and within bounded cold-sink count.
  template <class LoopDepthFn>
  static bool canSinkColdUses(const std::vector<u32>& sinkPcs, u32 defLoopDepth, LoopDepthFn&& loopDepthOf) {
    if (sinkPcs.empty())
      return true;
    if (sinkPcs.size() > kMaxColdSinks || defLoopDepth >= UINT32_MAX - 1u)
      return false;
    for (u32 pc : sinkPcs)
      if (loopDepthOf(pc) > defLoopDepth)
        return false;
    return true;
  }

  // Check if a virtual EA candidate can be materialized lazily on a cold bailout block.
  static bool canSinkIntoBailout(u64 lazyNestedMask, bool canBailoutBase) {
    return canBailoutBase && lazyNestedMask == 0;
  }
};

// --- 6. Endian-Safe Megamorphic Key Packing Helper ---
inline Inst* vmEmitPackedMegaKey(IRFunc* f, Block* b, Inst* sid, Inst* pid) {
  VmIRBuilder B{f};
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
  return B.bin(b, Op::Or, IT_W, B.binC(b, Op::Shl, sid, 32), pid);
#else
  return B.bin(b, Op::Or, IT_W, sid, B.binC(b, Op::Shl, pid, 32));
#endif
}
