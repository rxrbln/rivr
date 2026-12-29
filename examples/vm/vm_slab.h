// rivr - shared GC frame and slab allocator pool for example VMs
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include "comp/util.h"
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <type_traits>
#include <utility>
#include <vector>

struct VmGcFrame {
  VmGcFrame* prev;
  u64* slots;
  u64 count;
};
static_assert(std::is_standard_layout_v<VmGcFrame>, "VmGcFrame must be standard layout");

template <class T, size_t CHUNK = 4096>
struct VmSlabPool {
  std::vector<T*> chunks;
  std::vector<uint8_t> chunkEmpty;
  std::vector<size_t> emptyChunks;
  T* freeList = nullptr;
  size_t live = 0;

  VmSlabPool() = default;
  VmSlabPool(const VmSlabPool&) = delete;
  VmSlabPool& operator=(const VmSlabPool&) = delete;

  ~VmSlabPool() {
    for (T* c : chunks)
      std::free(c);
  }

  static constexpr size_t chunkSize() { return CHUNK; }

  T* allocChunk() {
    if (!emptyChunks.empty()) {
      size_t idx = emptyChunks.back();
      emptyChunks.pop_back();
      chunkEmpty[idx] = 0;
      return chunks[idx];
    }
    T* mem = (T*)std::calloc(CHUNK, sizeof(T));
    if (!mem)
      return nullptr;
    chunks.push_back(mem);
    chunkEmpty.push_back(0);
    return mem;
  }

  T* alloc() {
    if (!freeList) {
      T* mem = allocChunk();
      if (!mem)
        return nullptr;
      for (size_t i = 0; i + 1 < CHUNK; i++)
        mem[i].nextFree = &mem[i + 1];
      mem[CHUNK - 1].nextFree = nullptr;
      freeList = mem;
    }
    T* o = freeList;
    freeList = o->nextFree;
    if (freeList)
      __builtin_prefetch(freeList, 1, 1);
    o->nextFree = nullptr;
    live++;
    return o;
  }

  template <class Fn>
  void forEachChunk(Fn&& fn) {
    for (size_t ci = 0; ci < chunks.size(); ci++)
      if (!chunkEmpty[ci])
        fn(chunks[ci], CHUNK);
  }

  template <class Fn>
  void forEachChunk(Fn&& fn) const {
    for (size_t ci = 0; ci < chunks.size(); ci++)
      if (!chunkEmpty[ci])
        fn(chunks[ci], CHUNK);
  }

  template <class FinalizeFn>
  void sweep(u32 liveMask, u32 keepMask, u32 clearMask, FinalizeFn&& finalize) {
    for (size_t ci = 0; ci < chunks.size(); ci++) {
      if (chunkEmpty[ci])
        continue;
      T* c = chunks[ci];
      for (size_t i = 0; i < CHUNK; i++) {
        T& o = c[i];
        u32 fl = o.flags;
        if (!(fl & liveMask))
          continue;
        if (fl & keepMask) {
          o.flags = fl & ~clearMask;
        } else {
          finalize(o);
          o.flags = 0;
          o.nextFree = freeList;
          freeList = &o;
          live--;
        }
      }
    }
  }

  template <class FinalizeFn, class PrefetchFn>
  void sweepBumpable(u32 liveMask, u32 keepMask, u32 clearMask, FinalizeFn&& finalize, PrefetchFn&& prefetchElem) {
    freeList = nullptr;
    size_t totalLive = 0;
    for (size_t ci = 0; ci < chunks.size(); ci++) {
      if (chunkEmpty[ci])
        continue;
      T* c = chunks[ci];
      size_t chunkLive = 0;
      for (size_t i = 0; i < CHUNK; i++) {
        if (i + 4 < CHUNK) {
          __builtin_prefetch(&c[i + 4], 1, 0);
          prefetchElem(c[i + 4]);
        }
        T& o = c[i];
        u32 fl = o.flags;
        if (!(fl & liveMask)) {
          if (chunkLive) {
            o.nextFree = freeList;
            freeList = &o;
          }
          continue;
        }
        if (fl & keepMask) {
          o.flags = fl & ~clearMask;
          if (!chunkLive && i) {
            for (size_t j = 0; j < i; j++) {
              c[j].nextFree = freeList;
              freeList = &c[j];
            }
          }
          chunkLive++;
        } else {
          finalize(o);
          o.flags = 0;
          if (chunkLive) {
            o.nextFree = freeList;
            freeList = &o;
          }
        }
      }
      totalLive += chunkLive;
      if (chunkLive == 0) {
        chunkEmpty[ci] = 1;
        emptyChunks.push_back(ci);
      }
    }
    live = totalLive;
  }

  template <class FinalizeFn>
  void sweepBumpable(u32 liveMask, u32 keepMask, u32 clearMask, FinalizeFn&& finalize) {
    sweepBumpable(liveMask, keepMask, clearMask, std::forward<FinalizeFn>(finalize), [](const T&) {});
  }
};

// Power-of-two aligned bumpable GC slab pool with O(1) chunk header lookup and O(1) dead-chunk reclaim.
template <class T, size_t ALIGN_BYTES = 262144u, bool kDirtyFreeList = false>
struct VmAlignedSlabPool {
  struct alignas(alignof(T)) ChunkHdr {
    u32 hasMarked;
    u32 hasDirty;
    u32 bumpUsed;
    u32 chunkIdx;
    uint8_t pad[sizeof(T) - 4 * sizeof(u32)];
  };
  static_assert(sizeof(ChunkHdr) == sizeof(T), "ChunkHdr must match sizeof(T)");
  static constexpr size_t ALIGN = ALIGN_BYTES;
  static constexpr size_t CHUNK = ALIGN / sizeof(T) - 1u;

  std::vector<ChunkHdr*> chunks;
  std::vector<uint8_t> chunkEmpty;
  std::vector<size_t> emptyChunks;
  T* freeList = nullptr;
  size_t live = 0;

  VmAlignedSlabPool() = default;
  VmAlignedSlabPool(const VmAlignedSlabPool&) = delete;
  VmAlignedSlabPool& operator=(const VmAlignedSlabPool&) = delete;

  ~VmAlignedSlabPool() {
    for (ChunkHdr* h : chunks)
      std::free(h);
  }

  static inline ChunkHdr* chunkOf(T* p) { return (ChunkHdr*)((uintptr_t)p & ~(ALIGN - 1u)); }
  static inline T* elemsOf(ChunkHdr* h) { return (T*)(h + 1); }
  static inline void markDirty(T* p) { chunkOf(p)->hasDirty = 1; }
  static inline void markSlow(T* p) { chunkOf(p)->hasDirty = 1; }
  static inline void markChunk(T* p) { chunkOf(p)->hasMarked = 1; }
  static constexpr size_t chunkSize() { return CHUNK; }
  static inline void syncBump(T* bumpStart, T* bumpCur) {
    if (!bumpStart)
      return;
    ChunkHdr* h = chunkOf(bumpStart);
    u32 used = (u32)(bumpCur - elemsOf(h));
    if (used > h->bumpUsed)
      h->bumpUsed = used;
  }

  T* allocChunk() {
    if (!emptyChunks.empty()) {
      size_t idx = emptyChunks.back();
      emptyChunks.pop_back();
      chunkEmpty[idx] = 0;
      ChunkHdr* h = chunks[idx];
      h->hasMarked = 0;
      h->bumpUsed = 0;
      return elemsOf(h);
    }
    void* raw = nullptr;
    if (posix_memalign(&raw, ALIGN, ALIGN) != 0 || !raw)
      return nullptr;
    std::memset(raw, 0, ALIGN);
    ChunkHdr* h = (ChunkHdr*)raw;
    h->chunkIdx = (u32)chunks.size();
    chunks.push_back(h);
    chunkEmpty.push_back(0);
    return elemsOf(h);
  }

  inline T* popFree() {
    T* o = freeList;
    freeList = o->nextFree;
    if (freeList)
      __builtin_prefetch(freeList, 1, 1);
    o->nextFree = nullptr;
    live++;
    return o;
  }

  T* alloc() {
    if (!freeList) {
      T* mem = allocChunk();
      if (!mem)
        return nullptr;
      ChunkHdr* h = chunkOf(mem);
      h->bumpUsed = (u32)CHUNK;
      for (size_t i = 0; i < CHUNK; i++) {
        mem[i].flags = 0;
        mem[i].nextFree = (i + 1 < CHUNK) ? &mem[i + 1] : nullptr;
      }
      freeList = mem;
    }
    return popFree();
  }

  template <class Fn>
  void forEachChunk(Fn&& fn) {
    for (size_t ci = 0; ci < chunks.size(); ci++)
      if (!chunkEmpty[ci])
        fn(elemsOf(chunks[ci]), chunks[ci]->bumpUsed);
  }

  template <class FinalizeFn, class DirtyFn>
  void sweepBumpable(u32 liveMask, u32 keepMask, u32 clearMask, FinalizeFn&& finalize, DirtyFn&& isDirty) {
    using FlagsT = decltype(std::declval<T&>().flags);
    freeList = nullptr;
    size_t totalLive = 0;
    for (size_t ci = 0; ci < chunks.size(); ci++) {
      if (chunkEmpty[ci])
        continue;
      ChunkHdr* h = chunks[ci];
      if (!h->hasMarked && !h->hasDirty) {
        h->bumpUsed = 0;
        chunkEmpty[ci] = 1;
        emptyChunks.push_back(ci);
        continue;
      }
      T* c = elemsOf(h);
      u32 limit = h->bumpUsed;
      size_t chunkLive = 0;
      bool stillDirty = false;
      for (u32 i = 0; i < limit; i++) {
        if (i + 4 < limit)
          __builtin_prefetch(&c[i + 4], 1, 0);
        T& o = c[i];
        u32 fl = o.flags;
        if (!(fl & liveMask)) {
          if (chunkLive) {
            o.nextFree = freeList;
            freeList = &o;
            if constexpr (kDirtyFreeList)
              stillDirty = true;
          } else if constexpr (kDirtyFreeList) {
            if (o.nextFree)
              o.nextFree = nullptr;
          }
          continue;
        }
        if (fl & keepMask) {
          o.flags = (FlagsT)(fl & ~clearMask);
          if (isDirty(o, fl))
            stillDirty = true;
          if (!chunkLive && i) {
            for (u32 j = 0; j < i; j++) {
              c[j].nextFree = freeList;
              freeList = &c[j];
            }
            if constexpr (kDirtyFreeList)
              stillDirty = true;
          }
          chunkLive++;
        } else {
          finalize(o);
          o.flags = 0;
          if (chunkLive) {
            o.nextFree = freeList;
            freeList = &o;
            if constexpr (kDirtyFreeList)
              stillDirty = true;
          }
        }
      }
      h->hasMarked = 0;
      totalLive += chunkLive;
      if (chunkLive == 0) {
        h->hasDirty = 0;
        h->bumpUsed = 0;
        chunkEmpty[ci] = 1;
        emptyChunks.push_back(ci);
      } else {
        if (limit < CHUNK) {
          for (u32 i = limit; i < CHUNK; i++) {
            c[i].flags = 0;
            c[i].nextFree = freeList;
            freeList = &c[i];
          }
          h->bumpUsed = (u32)CHUNK;
          if constexpr (kDirtyFreeList)
            stillDirty = true;
        }
        h->hasDirty = stillDirty ? 1u : 0u;
      }
    }
    live = totalLive;
  }
};

// Fixed-size bucketed bump + free-list slab allocator with next-free prefetch.
template <size_t N>
struct VmBucketPool {
  std::vector<void*> slabs;
  void* freeList[N] = {};
  char* bump[N] = {};
  char* end[N] = {};

  VmBucketPool() = default;
  VmBucketPool(const VmBucketPool&) = delete;
  VmBucketPool& operator=(const VmBucketPool&) = delete;

  ~VmBucketPool() {
    for (void* s : slabs)
      std::free(s);
  }

  inline void* allocBucket(u32 b, size_t elemSz, size_t slabCount) {
    char* p = bump[b];
    if (__builtin_expect(p < end[b], 1)) {
      bump[b] = p + elemSz;
      return p;
    }
    if (__builtin_expect(freeList[b] != nullptr, 1)) {
      void* s = freeList[b];
      std::memcpy(&freeList[b], s, sizeof(void*));
      if (freeList[b])
        __builtin_prefetch(freeList[b], 1, 1);
      return s;
    }
    char* mem = (char*)std::malloc(slabCount * elemSz);
    if (!mem)
      return nullptr;
    slabs.push_back(mem);
    bump[b] = mem + elemSz;
    end[b] = mem + slabCount * elemSz;
    return mem;
  }

  inline void* allocFreeList(u32 b, size_t elemSz, size_t slabCount) {
    if (!freeList[b]) {
      char* mem = (char*)std::malloc(slabCount * elemSz);
      if (!mem)
        return nullptr;
      slabs.push_back(mem);
      for (size_t i = 0; i < slabCount; i++) {
        void* p = mem + i * elemSz;
        std::memcpy(p, &freeList[b], sizeof(void*));
        freeList[b] = p;
      }
    }
    void* s = freeList[b];
    std::memcpy(&freeList[b], s, sizeof(void*));
    if (freeList[b])
      __builtin_prefetch(freeList[b], 1, 1);
    return s;
  }

  inline void freeBucket(u32 b, void* p) {
    std::memcpy(p, &freeList[b], sizeof(void*));
    freeList[b] = p;
  }
};
