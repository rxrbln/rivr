// rivr - shared GC frame and slab allocator pool for example VMs
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include "comp/util.h"
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <type_traits>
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
