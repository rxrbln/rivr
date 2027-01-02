// rivr - shared GC frame and slab allocator pool for example VMs
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include "comp/util.h"
#include <atomic>
#include <cstddef>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <type_traits>
#include <utility>
#include <vector>
#ifdef _WIN32
#include <malloc.h>
#elif defined(__linux__) && !defined(__rivr__) && !defined(__SANITIZE_ADDRESS__)
#include <sys/mman.h>
#define VM_MAP_CHUNKS 1
#endif

struct VmGcFrame {
  VmGcFrame* prev;
  u64* slots;
  u64 count;
};
static_assert(std::is_standard_layout_v<VmGcFrame>, "VmGcFrame must be standard layout");

// Memory of `size` bytes at a multiple of `align`, both powers of two, or null. Where there is mmap() it goes back to the
// system when it is freed, which the heap of malloc() only does at its end
inline void* vmAllocChunk(size_t size, size_t align) {
#if defined(VM_MAP_CHUNKS)
  const auto map = [](size_t n) {
    void* p = mmap(nullptr, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return p == MAP_FAILED ? nullptr : (char*)p;
  };
  char* p = map(size);
  if (!p || !((uintptr_t)p & (align - 1)))
    return p;
  munmap(p, size);
  if (!(p = map(size + align)))
    return nullptr;
  const size_t lead = (0 - (uintptr_t)p) & (align - 1);
  if (lead)
    munmap(p, lead);
  munmap(p + lead + size, align - lead);
  return p + lead;
#elif defined(_WIN32)
  return _aligned_malloc(size, align);
#else
  void* p = nullptr;
  return posix_memalign(&p, align, size) ? nullptr : p;
#endif
}
inline void vmFreeChunk(void* p, [[maybe_unused]] size_t size) {
#if defined(VM_MAP_CHUNKS)
  if (p)
    munmap(p, size);
#elif defined(_WIN32)
  _aligned_free(p);
#else
  std::free(p);
#endif
}

// A list that says so when there is no memory for more, for use during a collection
template <class T>
class VmList {
public:
  VmList() = default;
  VmList(VmList&& o) noexcept { swap(o); }
  VmList& operator=(VmList&& o) noexcept {
    swap(o);
    return *this;
  }
  ~VmList() { std::free(p_); }

  bool push_back(T v) {
    if (__builtin_expect(n_ == cap_, 0) && !reserve(n_ + 1))
      return false;
    p_[n_++] = v;
    return true;
  }
  bool reserve(size_t cap) {
    if (cap <= cap_)
      return true;
    cap = std::max({cap, cap_ * 2, size_t(64)});
    T* const p = static_cast<T*>(std::realloc(p_, cap * sizeof(T)));
    if (!p)
      return false;
    p_ = p;
    cap_ = cap;
    return true;
  }
  // Moves the last n of them to the end of `to`, if there is memory
  bool moveLast(size_t n, VmList& to) {
    if (!to.reserve(to.n_ + n))
      return false;
    std::memcpy(to.p_ + to.n_, p_ + n_ - n, n * sizeof(T));
    to.n_ += n;
    n_ -= n;
    return true;
  }
  void eraseFirst(size_t n) {
    std::memmove(p_, p_ + n, (n_ - n) * sizeof(T));
    n_ -= n;
  }
  void pop_back() { n_--; }
  void clear() { n_ = 0; }
  void truncate(size_t n) { n_ = n; }
  T& front() { return p_[0]; }
  T& back() { return p_[n_ - 1]; }
  const T& front() const { return p_[0]; }
  const T& back() const { return p_[n_ - 1]; }
  T& operator[](size_t i) { return p_[i]; }
  const T& operator[](size_t i) const { return p_[i]; }
  size_t size() const { return n_; }
  bool empty() const { return !n_; }
  T* begin() { return p_; }
  T* end() { return p_ + n_; }
  const T* begin() const { return p_; }
  const T* end() const { return p_ + n_; }

private:
  static_assert(std::is_trivially_copyable_v<T>);
  void swap(VmList& o) {
    std::swap(p_, o.p_);
    std::swap(n_, o.n_);
    std::swap(cap_, o.cap_);
  }
  T* p_ = nullptr;
  size_t n_ = 0, cap_ = 0;
};

// Marked cells whose contents the collector still has to mark. Without memory for a longer list it leaves the cell
// out and sets `leftOut`: the collector then has to go through all marked cells again
template <class T>
class VmMarkList : public VmList<T> {
public:
  explicit VmMarkList(std::atomic<bool>& leftOut) : leftOut_(&leftOut) {}
  void push_back(T v) {
    if (__builtin_expect(!VmList<T>::push_back(v), 0))
      leftOut_->store(true, std::memory_order_relaxed);
  }

private:
  std::atomic<bool>* leftOut_;
};

// The chunks of a pool. Room for all that is noted about a chunk is made before it is added, so a sweep needs none
template <class Chunk>
struct VmChunkLists {
  VmList<Chunk*> chunks, byAddr;  // byAddr: the same by address, as far as sortChunks() has seen them
  VmList<uint8_t> chunkEmpty;
  VmList<size_t> emptyChunks;
  size_t nSorted = 0;

  bool room(size_t n) { return chunks.reserve(n) && byAddr.reserve(n) && chunkEmpty.reserve(n) && emptyChunks.reserve(n); }
  bool addChunk(Chunk* c) {
    if (!room(chunks.size() + 1))
      return false;
    chunks.push_back(c);
    byAddr.push_back(c);
    chunkEmpty.push_back(0);
    return true;
  }
  void sortChunks() {
    if (nSorted != byAddr.size())
      std::sort(byAddr.begin(), byAddr.end());
    nSorted = byAddr.size();
  }
};

template <class T, size_t CHUNK = 4096>
struct VmSlabPool : VmChunkLists<T> {
  using VmChunkLists<T>::chunks, VmChunkLists<T>::byAddr, VmChunkLists<T>::chunkEmpty, VmChunkLists<T>::emptyChunks;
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
    if (!mem || !this->addChunk(mem)) {
      std::free(mem);
      return nullptr;
    }
    return mem;
  }
  // The living cell that an address lies in, or null. After sortChunks()
  T* cellAt(uintptr_t p, u32 liveMask) const {
    if (byAddr.empty() || p < (uintptr_t)byAddr.front() || p >= (uintptr_t)(byAddr.back() + CHUNK))
      return nullptr;
    T* c = *(std::upper_bound(byAddr.begin(), byAddr.end(), p, [](uintptr_t a, T* b) { return a < (uintptr_t)b; }) - 1);
    const size_t i = (p - (uintptr_t)c) / sizeof(T);
    return i < CHUNK && (c[i].flags & liveMask) ? &c[i] : nullptr;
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

  void clearFlagMask(u32 liveMask, u32 clearMask) {
    for (size_t ci = 0; ci < chunks.size(); ci++) {
      if (chunkEmpty[ci])
        continue;
      T* c = chunks[ci];
      for (size_t i = 0; i < CHUNK; i++)
        if (c[i].flags & liveMask)
          c[i].flags &= ~clearMask;
    }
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

static inline u32 vmPopcnt64(u64 x) {
#ifdef __POPCNT__
  return (u32)__builtin_popcountll(x);
#else
  x -= (x >> 1) & 0x5555555555555555ULL;
  x = (x & 0x3333333333333333ULL) + ((x >> 2) & 0x3333333333333333ULL);
  return (u32)(((x + (x >> 4)) & 0x0f0f0f0f0f0f0f0fULL) * 0x0101010101010101ULL >> 56);
#endif
}

template <class T, u32 CARDS, size_t BM_WORDS>
struct alignas(alignof(T)) VmChunkHdr {
  u8 cardBytes[CARDS];
  u32 hasMarked;
  u32 hasDirty;
  u32 bumpUsed;
  u32 chunkIdx;
  u32 hasPinned;
  u32 hasYoung;
  u32 hasOld;
  u64 markBits[BM_WORDS];
  u64 dirtyBits[BM_WORDS];
  // While roots are marked: markBits before this major collection, with hadYoung for hasYoung. While another thread
  // sweeps the chunk: the dead cells that it leaves to the owner
  u64 otherBits[BM_WORDS];
  u32 hadYoung;
};

// Power-of-two aligned bumpable GC slab pool with O(1) chunk header lookup, optional per-chunk mark bitmap,
// optional zero-table in-header card marking for sticky-bit generational minor GC, and O(1) dead-chunk reclaim.
template <class T, size_t ALIGN_BYTES = 262144u, bool kDirtyFreeList = false, bool kUseBitmap = false,
          bool kUseGen = false>
struct VmAlignedSlabPool : VmChunkLists<VmChunkHdr<T, kUseGen ? 256u : 1u, kUseBitmap ? (ALIGN_BYTES / sizeof(T) + 63u) / 64u : 1u>> {
  static constexpr size_t ALIGN = ALIGN_BYTES;
  static constexpr u32 NUM_CARDS = 256u;
  static constexpr u32 CARD_SHIFT = []() constexpr {
    u32 s = 0;
    size_t v = ALIGN_BYTES >> 8;
    while (v > 1) {
      v >>= 1;
      s++;
    }
    return s;
  }();
  static_assert((size_t(1) << (CARD_SHIFT + 8)) == ALIGN_BYTES, "ALIGN_BYTES must be power of two >= 256");
  static constexpr size_t MAX_ELEMS = ALIGN / sizeof(T);
  static constexpr size_t BM_WORDS = kUseBitmap ? ((MAX_ELEMS + 63u) / 64u) : 1u;
  using ChunkHdr = VmChunkHdr<T, kUseGen ? NUM_CARDS : 1u, BM_WORDS>;
  static constexpr size_t HDR_SLOTS = (sizeof(ChunkHdr) + sizeof(T) - 1u) / sizeof(T);
  static constexpr size_t HDR_BYTES = HDR_SLOTS * sizeof(T);
  static constexpr size_t CHUNK = ALIGN / sizeof(T) - HDR_SLOTS;
  static_assert(!kUseGen || offsetof(ChunkHdr, cardBytes) == 0, "cardBytes must be at offset 0");
  static_assert(sizeof(ChunkHdr) <= HDR_BYTES, "ChunkHdr must fit in HDR_BYTES");

  using Lists = VmChunkLists<ChunkHdr>;
  using Lists::chunks, Lists::byAddr, Lists::chunkEmpty, Lists::emptyChunks;
  VmList<size_t> unsweptChunks;
  // Chunks that got old in a minor collection, with holes where cells have died. Marks say which ones live until the
  // next major collection, which sweeps all chunks
  VmList<ChunkHdr*> withHoles;
  T* freeList = nullptr;
  size_t live = 0;
  size_t nTaken = 0;  // chunks since the last collection
  // Who catches the error that there is no memory needs some: an untouched chunk, which also a pool without cells has,
  // or the last empty one. They are for use when the error was thrown
  void* reserve = nullptr;
  bool reserveOpen = false;

  VmAlignedSlabPool() = default;
  VmAlignedSlabPool(const VmAlignedSlabPool&) = delete;
  VmAlignedSlabPool& operator=(const VmAlignedSlabPool&) = delete;

  ~VmAlignedSlabPool() {
    for (ChunkHdr* h : chunks)
      vmFreeChunk(h, ALIGN);
    vmFreeChunk(reserve, ALIGN);
  }

  static inline ChunkHdr* chunkOf(T* p) { return (ChunkHdr*)((uintptr_t)p & ~(uintptr_t)(ALIGN - 1u)); }
  static inline T* elemsOf(ChunkHdr* h) { return (T*)((char*)h + HDR_BYTES); }
  static inline const T* elemsOf(const ChunkHdr* h) { return (const T*)((const char*)h + HDR_BYTES); }
  static inline u32 slotIdxOf(const ChunkHdr* h, const T* p) { return (u32)(p - elemsOf(h)); }
  static inline void markDirty(T* p) {
    ChunkHdr* h = chunkOf(p);
    if constexpr (kUseBitmap) {
      u32 idx = slotIdxOf(h, p);
      u64 bit = 1ULL << (idx & 63u);
      if (!(__atomic_load_n(&h->dirtyBits[idx >> 6], __ATOMIC_RELAXED) & bit))
        __atomic_fetch_or(&h->dirtyBits[idx >> 6], bit, __ATOMIC_RELAXED);
    }
    if (!__atomic_load_n(&h->hasDirty, __ATOMIC_RELAXED))
      __atomic_store_n(&h->hasDirty, 1u, __ATOMIC_RELAXED);
  }
  static inline void markSlow(T* p) { markDirty(p); }
  static inline void markChunk(T* p) { chunkOf(p)->hasMarked = 1; }
  static inline void markPinned(T* p) {
    ChunkHdr* h = chunkOf(p);
    h->hasPinned = 1;
    if constexpr (kUseBitmap) {
      u32 idx = slotIdxOf(h, p);
      h->markBits[idx >> 6] |= 1ULL << (idx & 63u);
      h->hasMarked = 1;
    }
  }
  static inline void writeBarrier(T* p) {
    if constexpr (kUseGen) {
      uintptr_t addr = (uintptr_t)p;
      ChunkHdr* h = (ChunkHdr*)(addr & ~(uintptr_t)(ALIGN - 1u));
      h->cardBytes[(addr & (uintptr_t)(ALIGN - 1u)) >> CARD_SHIFT] = 1;
    }
  }
  static inline void clearCards(ChunkHdr* h) {
    if constexpr (kUseGen)
      std::memset(h->cardBytes, 0, NUM_CARDS);
  }
  static inline bool isMarkedBit(const T* p) {
    const ChunkHdr* h = chunkOf(const_cast<T*>(p));
    u32 idx = slotIdxOf(h, p);
    return (h->markBits[idx >> 6] & (1ULL << (idx & 63u))) != 0;
  }
  static inline bool testAndSetMark(T* p) {
    ChunkHdr* h = chunkOf(p);
    u32 idx = slotIdxOf(h, p);
    u64 bit = 1ULL << (idx & 63u);
    u64& w = h->markBits[idx >> 6];
    if (w & bit)
      return false;
    w |= bit;
    h->hasMarked = 1;
    return true;
  }
  static inline bool atomicTestAndSetMark(T* p) {
    ChunkHdr* h = chunkOf(p);
    u32 idx = slotIdxOf(h, p);
    u64 bit = 1ULL << (idx & 63u);
    if (__atomic_load_n(&h->markBits[idx >> 6], __ATOMIC_RELAXED) & bit)
      return false;
    if (__atomic_fetch_or(&h->markBits[idx >> 6], bit, __ATOMIC_RELAXED) & bit)
      return false;
    if (!__atomic_load_n(&h->hasMarked, __ATOMIC_RELAXED))
      __atomic_store_n(&h->hasMarked, 1u, __ATOMIC_RELAXED);
    return true;
  }
  static constexpr size_t chunkSize() { return CHUNK; }
  static inline void syncBump(T* bumpStart, T* bumpCur) {
    if (!bumpStart)
      return;
    ChunkHdr* h = chunkOf(bumpStart);
    u32 used = (u32)(bumpCur - elemsOf(h));
    if (used > h->bumpUsed)
      h->bumpUsed = used;
  }

  size_t nEmpty() const { return emptyChunks.size() - (!reserve && !reserveOpen && !emptyChunks.empty()); }
  T* allocChunk() {
    nTaken++;
    if (!reserve && !reserveOpen)
      reserve = vmAllocChunk(ALIGN, ALIGN);
    if (nEmpty()) {
      if (emptyChunks.size() > 1)
        reserveOpen = false;
      size_t idx = emptyChunks.back();
      emptyChunks.pop_back();
      chunkEmpty[idx] = 0;
      ChunkHdr* h = chunks[idx];
      h->hasMarked = 0;
      h->bumpUsed = 0;
      h->hasOld = 0;
      h->hasYoung = 1;
      clearCards(h);
      return elemsOf(h);
    }
    // With room in the lists for the reserve
    const size_t n = chunks.size() + 2;
    void* raw = (reserve || reserveOpen) && unsweptChunks.reserve(n) && this->room(n) ? vmAllocChunk(ALIGN, ALIGN) : nullptr;
    if (raw && reserveOpen) {  // the script comes first then
      reserve = vmAllocChunk(ALIGN, ALIGN);
      reserveOpen = !reserve;
    }
    return raw ? elemsOf(addRaw(raw)) : nullptr;
  }
  // After a collection. While the last one is in use only if there is also memory for the script
  void takeReserve() {
    if (reserve)
      return;
    reserve = vmAllocChunk(ALIGN, ALIGN);
    if (!reserveOpen)
      return;
    void* const more = reserve ? vmAllocChunk(ALIGN, ALIGN) : nullptr;
    vmFreeChunk(more, ALIGN);
    if (more)
      reserveOpen = false;
    else
      vmFreeChunk(std::exchange(reserve, nullptr), ALIGN);
  }
  void useReserve() {
    if (const size_t n = chunks.size() + 1; reserve && unsweptChunks.reserve(n) && this->room(n)) {
      ChunkHdr* h = addRaw(std::exchange(reserve, nullptr));
      h->hasYoung = 0;
      chunkEmpty[h->chunkIdx] = 1;
      emptyChunks.push_back(h->chunkIdx);
    }
    reserveOpen = !reserve;
  }
  ChunkHdr* addRaw(void* raw) {
    std::memset(raw, 0, kUseBitmap ? HDR_BYTES : ALIGN);
    ChunkHdr* h = (ChunkHdr*)raw;
    h->chunkIdx = (u32)chunks.size();
    h->hasYoung = 1;
    this->addChunk(h);
    return h;
  }
  // Gives empty chunks back to the system, except `keep` of them. Nothing may be unswept, as the numbers of the chunks
  // change. The last one stays if it is the reserve
  void releaseEmpty(size_t keep) {
    keep = std::max<size_t>(keep, !reserve);
    if (emptyChunks.size() <= keep)
      return;
    const size_t n = emptyChunks.size() - keep;
    for (size_t i = 0; i < n; i++) {
      vmFreeChunk(chunks[emptyChunks[i]], ALIGN);
      chunks[emptyChunks[i]] = nullptr;
    }
    size_t w = 0;
    emptyChunks.clear();
    for (size_t ci = 0; ci < chunks.size(); ci++)
      if (ChunkHdr* h = chunks[ci]) {
        h->chunkIdx = (u32)w;
        chunks[w] = byAddr[w] = h;
        if ((chunkEmpty[w] = chunkEmpty[ci]))
          emptyChunks.push_back(w);
        w++;
      }
    chunks.truncate(w);
    byAddr.truncate(w);
    chunkEmpty.truncate(w);
    this->nSorted = 0;
  }
  // The living cell that an address lies in, or null. After sortChunks(), during a collection. Dead cells keep their
  // flags in a chunk without young ones: the marks tell them, unless the last sweep has cleared these (!sticky)
  T* cellAt(uintptr_t p, u32 liveMask, bool major, bool sticky) const {
    const uintptr_t base = p & ~(uintptr_t)(ALIGN - 1u);
    if (byAddr.empty() || base < (uintptr_t)byAddr.front() || base > (uintptr_t)byAddr.back() || p < base + HDR_BYTES)
      return nullptr;
    if (!std::binary_search(byAddr.begin(), byAddr.end(), (ChunkHdr*)base))
      return nullptr;
    ChunkHdr* h = (ChunkHdr*)base;
    const size_t i = (p - base - HDR_BYTES) / sizeof(T);
    if (i >= h->bumpUsed || !(elemsOf(h)[i].flags & liveMask))
      return nullptr;
    if (major ? sticky && !h->hadYoung && !(h->otherBits[i >> 6] >> (i & 63u) & 1u) : !h->hasYoung)
      return nullptr;
    return &elemsOf(h)[i];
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

  // During a collection, after the marking
  template <class Fn>
  void forEachMarked(Fn&& fn) {
    for (size_t ci = 0; ci < chunks.size(); ci++) {
      ChunkHdr* h = chunks[ci];
      if (chunkEmpty[ci] || !h->hasMarked)
        continue;
      for (u32 w = 0; w < (h->bumpUsed + 63u) >> 6; w++)
        for (u64 m = h->markBits[w]; m; m &= m - 1)
          fn(elemsOf(h)[(w << 6) + (u32)__builtin_ctzll(m)]);
    }
  }

  template <class Fn>
  void forEachDirtyChunk(Fn&& fn) {
    for (size_t ci = 0; ci < chunks.size(); ci++)
      if (!chunkEmpty[ci] && chunks[ci]->hasDirty)
        fn(elemsOf(chunks[ci]), chunks[ci]->bumpUsed);
  }

  template <class Fn>
  void forEachDirtySlot(Fn&& fn) {
    for (size_t ci = 0; ci < chunks.size(); ci++) {
      if (chunkEmpty[ci] || !chunks[ci]->hasDirty)
        continue;
      ChunkHdr* h = chunks[ci];
      T* elems = elemsOf(h);
      u32 limit = h->bumpUsed;
      if constexpr (kUseBitmap) {
        u32 nWords = (limit + 63u) >> 6;
        for (u32 w = 0; w < nWords; w++) {
          u64 dm = h->dirtyBits[w];
          if (!dm)
            continue;
          u32 base = w << 6;
          while (dm) {
            u32 b = (u32)__builtin_ctzll(dm);
            dm &= dm - 1;
            u32 idx = base + b;
            if (idx >= limit)
              break;
            fn(elems[idx]);
          }
        }
      } else {
        for (u32 i = 0; i < limit; i++)
          fn(elems[i]);
      }
    }
  }

  inline size_t chunkLiveCount(size_t ci) const {
    if constexpr (!kUseBitmap)
      return CHUNK;
    const ChunkHdr* h = chunks[ci];
    if (!h->hasMarked)
      return 0;
    u32 nWords = (h->bumpUsed + 63u) >> 6;
    size_t n = 0;
    for (u32 w = 0; w < nWords; w++)
      n += (size_t)vmPopcnt64(h->markBits[w]);
    return n;
  }

  // Before the pool takes a new chunk: hands an old one over to the sweep, if half of it or more is free
  bool sweepHoles() {
    while (!withHoles.empty()) {
      const size_t ci = withHoles.back()->chunkIdx;
      withHoles.pop_back();
      if (chunkLiveCount(ci) * 2 <= CHUNK)
        return unsweptChunks.push_back(ci);
    }
    return false;
  }

  inline void selectSparsestUnswept() {
    if constexpr (!kUseBitmap)
      return;
    size_t n = unsweptChunks.size();
    if (n <= 1)
      return;
    size_t scan = n < 16u ? n : 16u;
    size_t bestIdx = n - 1u;
    size_t bestLive = chunkLiveCount(unsweptChunks[bestIdx]);
    for (size_t k = 1; k < scan && bestLive > 0; k++) {
      size_t idx = n - 1u - k;
      size_t lv = chunkLiveCount(unsweptChunks[idx]);
      if (lv < bestLive) {
        bestLive = lv;
        bestIdx = idx;
      }
    }
    if (bestIdx != n - 1u)
      std::swap(unsweptChunks[bestIdx], unsweptChunks[n - 1u]);
  }

  // Clear all sticky mark bits and cards before a major GC so every live object is re-marked and every chunk swept.
  void clearAllMarksForMajor() {
    if constexpr (!kUseBitmap)
      return;
    for (size_t ci = 0; ci < chunks.size(); ci++) {
      if (chunkEmpty[ci])
        continue;
      ChunkHdr* h = chunks[ci];
      u32 nWords = (h->bumpUsed + 63u) >> 6;
      std::memcpy(h->otherBits, h->markBits, nWords * sizeof(u64));
      h->hadYoung = h->hasYoung;
      if (h->hasMarked) {
        std::memset(h->markBits, 0, nWords * sizeof(u64));
        h->hasMarked = 0;
      }
      h->hasOld = 0;
      h->hasYoung = 1;
      clearCards(h);
    }
  }

  // Scan all old (marked) slots in dirty cards of chunks with hasOld == 1 and clear processed cards.
  template <class Fn>
  void forEachDirtyOld(Fn&& fn) {
    if constexpr (!kUseGen || !kUseBitmap)
      return;
    for (size_t ci = 0; ci < chunks.size(); ci++) {
      if (chunkEmpty[ci])
        continue;
      ChunkHdr* h = chunks[ci];
      if (!h->hasOld) {
        clearCards(h);
        continue;
      }
      constexpr u32 kCardWords = NUM_CARDS / 8u;
      u64 any = 0;
      for (u32 k = 0; k < kCardWords; k++) {
        u64 w;
        std::memcpy(&w, &h->cardBytes[k * 8], 8);
        any |= w;
      }
      if (!any)
        continue;
      T* elems = elemsOf(h);
      u32 limit = h->bumpUsed;
      for (u32 k = 0; k < kCardWords; k++) {
        u64 w;
        std::memcpy(&w, &h->cardBytes[k * 8], 8);
        if (!w)
          continue;
        for (u32 j = 0; j < 8; j++) {
          u32 c = k * 8 + j;
          if (!h->cardBytes[c])
            continue;
          h->cardBytes[c] = 0;
          size_t byteLo = (size_t)c << CARD_SHIFT;
          size_t byteHi = (size_t)(c + 1u) << CARD_SHIFT;
          if (byteHi <= HDR_BYTES)
            continue;
          u32 lo = (byteLo > HDR_BYTES) ? (u32)((byteLo - HDR_BYTES) / sizeof(T)) : 0u;
          u32 hi = (u32)((byteHi - HDR_BYTES + sizeof(T) - 1u) / sizeof(T));
          if (hi > limit)
            hi = limit;
          if (lo >= hi)
            continue;
          u32 wLo = lo >> 6, wHi = (hi - 1u) >> 6;
          for (u32 wi = wLo; wi <= wHi; wi++) {
            u64 m = h->markBits[wi];
            if (wi == wLo && (lo & 63u))
              m &= ~((1ULL << (lo & 63u)) - 1ULL);
            if (wi == wHi && (hi & 63u))
              m &= (1ULL << (hi & 63u)) - 1ULL;
            u32 base = wi << 6;
            while (m) {
              u32 b = (u32)__builtin_ctzll(m);
              m &= m - 1;
              if (m) {
                u32 nb = (u32)__builtin_ctzll(m);
                __builtin_prefetch(&elems[base + nb], 0, 1);
              }
              fn(&elems[base + b]);
            }
          }
        }
      }
    }
  }

  inline size_t activeChunkCount() const { return chunks.size() - emptyChunks.size(); }
  inline size_t oldChunkCount() const {
    size_t n = 0;
    for (size_t ci = 0; ci < chunks.size(); ci++)
      if (!chunkEmpty[ci] && chunks[ci]->hasOld)
        n++;
    return n;
  }

  inline bool hasUnswept() const { return !unsweptChunks.empty(); }

  void beginLazySweep(bool minor = false) {
    freeList = nullptr;
    if (!minor) {
      live = 0;
      withHoles.clear();
    }
    unsweptChunks.clear();
    for (size_t ci = 0; ci < chunks.size(); ci++) {
      if (chunkEmpty[ci])
        continue;
      ChunkHdr* h = chunks[ci];
      if (minor && !h->hasYoung)
        continue;
      if (!h->hasMarked && !h->hasDirty && !h->hasPinned) {
        h->bumpUsed = 0;
        h->hasOld = 0;
        h->hasYoung = 0;
        clearCards(h);
        chunkEmpty[ci] = 1;
        emptyChunks.push_back(ci);
      } else if (minor && !h->hasDirty && !h->hasPinned) {
        // O(1) minor promotion: no dead slots have external resources, so their holes wait until cells are needed.
        h->hasOld = 1;
        h->hasYoung = 0;
        withHoles.push_back(h);
      } else {
        unsweptChunks.push_back(ci);
      }
    }
  }

  struct SweptChunk {
    size_t ci;
    T* head;
    T* tail;
    size_t freed;
    size_t liveCount;
    bool isEmpty;
    bool anySlow;  // see otherBits
    bool builtFree = false;  // no other dead cell has kept its flags
  };

  // Offline sweep of any non-pinned bitmap chunk. dirty is its hasDirty from before the sweep was handed to a worker:
  // the owner may set hasDirty meanwhile, but only for living objects, and this only looks at dead ones.
  // tryOfflineFin(o, fl) returns true if finalized safely on the worker thread; false leaves o to the owner.
  template <class OfflineFinFn>
  static SweptChunk sweepChunkOffline(size_t ci, ChunkHdr* h, bool dirty, u32 liveMask, OfflineFinFn&& tryOfflineFin,
                                      bool buildFreeList = true, bool stickyMarks = false, bool clearDeadFlags = true) {
    T* c = elemsOf(h);
    u32 limit = h->bumpUsed;
    u32 nWords = (limit + 63u) >> 6;
    size_t chunkLive = 0;
    if (h->hasMarked)
      for (u32 w = 0; w < nWords; w++)
        chunkLive += (size_t)vmPopcnt64(h->markBits[w]);
    SweptChunk out{ci, nullptr, nullptr, 0, chunkLive, false, false, buildFreeList};
    const auto leaveToOwner = [&](u32 i) {
      if (!std::exchange(out.anySlow, true))
        std::memset(h->otherBits, 0, sizeof(h->otherBits));
      h->otherBits[i >> 6] |= 1ULL << (i & 63u);
    };
    if (chunkLive == 0) {
      if (dirty) {
        for (u32 w = 0; w < nWords; w++) {
          u64 dm = __atomic_load_n(&h->dirtyBits[w], __ATOMIC_RELAXED);
          if (!dm)
            continue;
          __atomic_store_n(&h->dirtyBits[w], 0ULL, __ATOMIC_RELAXED);
          u32 base = w << 6;
          while (dm) {
            u32 b = (u32)__builtin_ctzll(dm);
            dm &= dm - 1;
            u32 idx = base + b;
            if (idx >= limit)
              break;
            T& o = c[idx];
            u32 fl = o.flags;
            if (fl & liveMask) {
              if (tryOfflineFin(o, fl))
                o.flags = 0;
              else
                leaveToOwner(idx);
            }
          }
        }
      }
      if (h->hasMarked)
        std::memset(h->markBits, 0, nWords * sizeof(u64));
      h->hasMarked = 0;
      h->hasOld = 0;
      h->hasYoung = 0;
      clearCards(h);
      out.freed = CHUNK;
      out.isEmpty = true;
      return out;
    }
    if (chunkLive == CHUNK) {
      if (!stickyMarks) {
        std::memset(h->markBits, 0, nWords * sizeof(u64));
        h->hasMarked = 0;
      } else {
        h->hasMarked = 1;
        h->hasOld = 1;
      }
      h->hasYoung = 0;
      return out;
    }
    T dummy{};
    T* tail = &dummy;
    size_t freed = 0;
    if (!dirty) {
      if (buildFreeList) {
        for (u32 w = 0; w < nWords; w++) {
          u64 unm = ~h->markBits[w];
          if (!stickyMarks)
            h->markBits[w] = 0;
          if (w + 1 == nWords && (limit & 63u))
            unm &= (1ULL << (limit & 63u)) - 1ULL;
          u32 base = w << 6;
          if (unm == ~0ULL) {
            T* p = &c[base];
            tail->nextFree = p;
            for (u32 i = 0; i < 63; i++) {
              p[i].flags = 0;
              p[i].nextFree = &p[i + 1];
            }
            p[63].flags = 0;
            tail = &p[63];
            freed += 64;
            continue;
          }
          if (!unm)
            continue;
          while (unm) {
            u32 b = (u32)__builtin_ctzll(unm);
            unm &= unm - 1;
            if (unm)
              __builtin_prefetch(&c[base + (u32)__builtin_ctzll(unm)], 1, 0);
            T& o = c[base + b];
            o.flags = 0;
            tail->nextFree = &o;
            tail = &o;
          }
        }
        freed = limit - chunkLive;
      } else if (clearDeadFlags) {
        for (u32 w = 0; w < nWords; w++) {
          u64 unm = ~h->markBits[w];
          if (!stickyMarks)
            h->markBits[w] = 0;
          if (w + 1 == nWords && (limit & 63u))
            unm &= (1ULL << (limit & 63u)) - 1ULL;
          u32 base = w << 6;
          if (unm == ~0ULL) {
            T* p = &c[base];
            for (u32 i = 0; i < 64; i++)
              p[i].flags = 0;
            continue;
          }
          while (unm) {
            u32 b = (u32)__builtin_ctzll(unm);
            unm &= unm - 1;
            c[base + b].flags = 0;
          }
        }
      } else if (!stickyMarks) {
        std::memset(h->markBits, 0, nWords * sizeof(u64));
      }
    } else if (!buildFreeList && !clearDeadFlags) {
      for (u32 w = 0; w < nWords; w++) {
        u64 unm = ~h->markBits[w];
        if (!stickyMarks)
          h->markBits[w] = 0;
        if (w + 1 == nWords && (limit & 63u))
          unm &= (1ULL << (limit & 63u)) - 1ULL;
        u64 dm = __atomic_load_n(&h->dirtyBits[w], __ATOMIC_RELAXED) & unm;
        if (!dm)
          continue;
        __atomic_fetch_and(&h->dirtyBits[w], ~dm, __ATOMIC_RELAXED);
        u32 base = w << 6;
        while (dm) {
          u32 b = (u32)__builtin_ctzll(dm);
          dm &= dm - 1;
          T& o = c[base + b];
          u32 fl = o.flags;
          if (fl & liveMask) {
            if (!tryOfflineFin(o, fl))
              leaveToOwner(base + b);
            else
              o.flags = 0;
          }
        }
      }
    } else {
      for (u32 w = 0; w < nWords; w++) {
        u64 unm = ~h->markBits[w];
        if (!stickyMarks)
          h->markBits[w] = 0;
        if (w + 1 == nWords && (limit & 63u))
          unm &= (1ULL << (limit & 63u)) - 1ULL;
        if (!unm)
          continue;
        u64 dm = __atomic_load_n(&h->dirtyBits[w], __ATOMIC_RELAXED) & unm;
        u32 base = w << 6;
        if (!dm) {
          if (buildFreeList) {
            if (unm == ~0ULL) {
              T* p = &c[base];
              tail->nextFree = p;
              for (u32 i = 0; i < 63; i++) {
                p[i].flags = 0;
                p[i].nextFree = &p[i + 1];
              }
              p[63].flags = 0;
              tail = &p[63];
              freed += 64;
              continue;
            }
            while (unm) {
              u32 b = (u32)__builtin_ctzll(unm);
              unm &= unm - 1;
              if (unm)
                __builtin_prefetch(&c[base + (u32)__builtin_ctzll(unm)], 1, 0);
              T& o = c[base + b];
              o.flags = 0;
              tail->nextFree = &o;
              tail = &o;
              freed++;
            }
          } else {
            while (unm) {
              u32 b = (u32)__builtin_ctzll(unm);
              unm &= unm - 1;
              c[base + b].flags = 0;
            }
          }
          continue;
        }
        __atomic_fetch_and(&h->dirtyBits[w], ~dm, __ATOMIC_RELAXED);
        while (unm) {
          u32 b = (u32)__builtin_ctzll(unm);
          unm &= unm - 1;
          if (unm)
            __builtin_prefetch(&c[base + (u32)__builtin_ctzll(unm)], 1, 0);
          T& o = c[base + b];
          if ((dm >> b) & 1ULL) {
            u32 fl = o.flags;
            if (fl & liveMask) {
              if (!tryOfflineFin(o, fl)) {
                leaveToOwner(base + b);
                continue;
              }
              o.flags = 0;
            }
          } else {
            o.flags = 0;
          }
          if (buildFreeList) {
            tail->nextFree = &o;
            tail = &o;
            freed++;
          }
        }
      }
    }
    if (buildFreeList && limit < CHUNK) {
      for (u32 i = limit; i < CHUNK; i++) {
        c[i].flags = 0;
        tail->nextFree = &c[i];
        tail = &c[i];
        freed++;
      }
      h->bumpUsed = (u32)CHUNK;
    }
    tail->nextFree = nullptr;
    if (!stickyMarks) {
      h->hasMarked = 0;
    } else {
      h->hasMarked = 1;
      h->hasOld = 1;
    }
    h->hasYoung = 0;
    if (tail != &dummy) {
      out.head = dummy.nextFree;
      out.tail = tail;
    }
    out.freed = freed;
    return out;
  }

  template <class Fn>
  static void forEachLeft(ChunkHdr* h, Fn&& fn) {
    for (size_t w = 0; w < BM_WORDS; w++)
      for (u64 m = h->otherBits[w]; m; m &= m - 1)
        fn(elemsOf(h) + (w << 6) + __builtin_ctzll(m));
  }

  template <class FinalizeFn>
  size_t applySweptChunk(SweptChunk& sc, FinalizeFn&& finalize, bool addToFreeList = true) {
    live += sc.liveCount;
    size_t extraFreed = 0;
    if (sc.isEmpty) {
      ChunkHdr* h = chunks[sc.ci];
      if (sc.anySlow)
        forEachLeft(h, [&](T* p) {
          finalize(*p);
          p->flags = 0;
        });
      if constexpr (kUseBitmap)
        if (h->hasDirty)
          std::memset(h->dirtyBits, 0, sizeof(h->dirtyBits));
      h->hasDirty = 0;
      h->bumpUsed = 0;
      h->hasOld = 0;
      h->hasYoung = 0;
      clearCards(h);
      chunkEmpty[sc.ci] = 1;
      emptyChunks.push_back(sc.ci);
      return sc.freed;
    }
    bool anyFreeAdded = false;
    if (addToFreeList && sc.head) {
      sc.tail->nextFree = freeList;
      freeList = sc.head;
      anyFreeAdded = true;
    }
    ChunkHdr* h = chunks[sc.ci];
    if (sc.anySlow)
      forEachLeft(h, [&](T* p) {
        finalize(*p);
        p->flags = 0;
        if (addToFreeList && sc.builtFree) {
          p->nextFree = freeList;
          freeList = p;
          anyFreeAdded = true;
        }
        extraFreed++;
      });
    if constexpr (kUseBitmap) {
      if (h->hasDirty) {
        u32 nWords = (h->bumpUsed + 63u) >> 6;
        u64 anyD = 0;
        for (u32 w = 0; w < nWords; w++)
          anyD |= h->dirtyBits[w];
        if (!anyD)
          h->hasDirty = 0;
      }
    }
    if (anyFreeAdded)
      h->hasYoung = 1;
    return sc.freed + extraFreed;
  }

  template <class FinalizeFn, class DirtyFn>
  size_t sweepChunk(size_t ci, u32 liveMask, u32 keepMask, u32 clearMask, FinalizeFn&& finalize, DirtyFn&& isDirty,
                    bool buildFreeList = true, bool stickyMarks = false, bool clearDeadFlags = true) {
    ChunkHdr* h = chunks[ci];
    T* c = elemsOf(h);
    u32 limit = h->bumpUsed;
    if constexpr (kUseBitmap) {
      u32 nWords = (limit + 63u) >> 6;
      if (!h->hasPinned) {
        size_t chunkLive = 0;
        if (h->hasMarked)
          for (u32 w = 0; w < nWords; w++)
            chunkLive += (size_t)vmPopcnt64(h->markBits[w]);
        if (chunkLive == 0) {
          if (h->hasDirty) {
            for (u32 w = 0; w < nWords; w++) {
              u64 dm = h->dirtyBits[w];
              if (!dm)
                continue;
              h->dirtyBits[w] = 0;
              u32 base = w << 6;
              while (dm) {
                u32 b = (u32)__builtin_ctzll(dm);
                dm &= dm - 1;
                u32 idx = base + b;
                if (idx >= limit)
                  break;
                if (c[idx].flags & liveMask) {
                  finalize(c[idx]);
                  c[idx].flags = 0;
                }
              }
            }
          }
          if (h->hasMarked)
            std::memset(h->markBits, 0, nWords * sizeof(u64));
          h->hasMarked = 0;
          h->hasDirty = 0;
          h->bumpUsed = 0;
          h->hasOld = 0;
          h->hasYoung = 0;
          clearCards(h);
          chunkEmpty[ci] = 1;
          emptyChunks.push_back(ci);
          return CHUNK;
        }
        if (chunkLive == CHUNK) {
          if (!stickyMarks) {
            std::memset(h->markBits, 0, nWords * sizeof(u64));
            h->hasMarked = 0;
          } else {
            h->hasMarked = 1;
            h->hasOld = 1;
          }
          h->hasYoung = 0;
          live += CHUNK;
          return 0;
        }
        size_t freed = 0;
        if (!h->hasDirty) {
          if (!buildFreeList && !clearDeadFlags) {
            if (!stickyMarks)
              std::memset(h->markBits, 0, nWords * sizeof(u64));
          } else if (buildFreeList) {
            T dummy{};
            T* tail = &dummy;
            for (u32 w = 0; w < nWords; w++) {
              u64 unm = ~h->markBits[w];
              if (!stickyMarks)
                h->markBits[w] = 0;
              if (w + 1 == nWords && (limit & 63u))
                unm &= (1ULL << (limit & 63u)) - 1ULL;
              u32 base = w << 6;
              if (unm == ~0ULL) {
                T* p = &c[base];
                tail->nextFree = p;
                for (u32 i = 0; i < 63; i++) {
                  p[i].flags = 0;
                  p[i].nextFree = &p[i + 1];
                }
                p[63].flags = 0;
                tail = &p[63];
                freed += 64;
                continue;
              }
              if (!unm)
                continue;
              while (unm) {
                u32 b = (u32)__builtin_ctzll(unm);
                unm &= unm - 1;
                if (unm)
                  __builtin_prefetch(&c[base + (u32)__builtin_ctzll(unm)], 1, 0);
                T& o = c[base + b];
                o.flags = 0;
                tail->nextFree = &o;
                tail = &o;
                freed++;
              }
            }
            if (tail != &dummy) {
              tail->nextFree = freeList;
              freeList = dummy.nextFree;
            }
          } else {
            for (u32 w = 0; w < nWords; w++) {
              u64 unm = ~h->markBits[w];
              if (!stickyMarks)
                h->markBits[w] = 0;
              if (w + 1 == nWords && (limit & 63u))
                unm &= (1ULL << (limit & 63u)) - 1ULL;
              u32 base = w << 6;
              while (unm) {
                u32 b = (u32)__builtin_ctzll(unm);
                unm &= unm - 1;
                c[base + b].flags = 0;
              }
            }
          }
        } else if (!buildFreeList && !clearDeadFlags) {
          u64 anyLiveDirty = 0;
          for (u32 w = 0; w < nWords; w++) {
            u64 unm = ~h->markBits[w];
            if (!stickyMarks)
              h->markBits[w] = 0;
            if (w + 1 == nWords && (limit & 63u))
              unm &= (1ULL << (limit & 63u)) - 1ULL;
            u64 dm = h->dirtyBits[w] & unm;
            if (dm) {
              h->dirtyBits[w] &= ~dm;
              u32 base = w << 6;
              while (dm) {
                u32 b = (u32)__builtin_ctzll(dm);
                dm &= dm - 1;
                T& o = c[base + b];
                if (o.flags & liveMask) {
                  finalize(o);
                  o.flags = 0;
                }
              }
            }
            anyLiveDirty |= h->dirtyBits[w];
          }
          if (!anyLiveDirty)
            h->hasDirty = 0;
        } else {
          T dummy{};
          T* tail = &dummy;
          u64 anyLiveDirty = 0;
          for (u32 w = 0; w < nWords; w++) {
            u64 unm = ~h->markBits[w];
            if (!stickyMarks)
              h->markBits[w] = 0;
            if (w + 1 == nWords && (limit & 63u))
              unm &= (1ULL << (limit & 63u)) - 1ULL;
            u64 dm = h->dirtyBits[w] & unm;
            if (dm)
              h->dirtyBits[w] &= ~dm;
            anyLiveDirty |= h->dirtyBits[w];
            if (!unm)
              continue;
            u32 base = w << 6;
            if (!dm && buildFreeList && unm == ~0ULL) {
              T* p = &c[base];
              tail->nextFree = p;
              for (u32 i = 0; i < 63; i++) {
                p[i].flags = 0;
                p[i].nextFree = &p[i + 1];
              }
              p[63].flags = 0;
              tail = &p[63];
              freed += 64;
              continue;
            }
            while (unm) {
              u32 b = (u32)__builtin_ctzll(unm);
              unm &= unm - 1;
              if (unm)
                __builtin_prefetch(&c[base + (u32)__builtin_ctzll(unm)], 1, 0);
              T& o = c[base + b];
              if ((dm >> b) & 1ULL) {
                if (o.flags & liveMask) {
                  finalize(o);
                  o.flags = 0;
                }
              } else {
                o.flags = 0;
              }
              if (buildFreeList) {
                tail->nextFree = &o;
                tail = &o;
                freed++;
              }
            }
          }
          if (buildFreeList && tail != &dummy) {
            tail->nextFree = freeList;
            freeList = dummy.nextFree;
          }
          if (!anyLiveDirty)
            h->hasDirty = 0;
        }
        if (buildFreeList && limit < CHUNK) {
          for (u32 i = limit; i < CHUNK; i++) {
            c[i].flags = 0;
            c[i].nextFree = freeList;
            freeList = &c[i];
            freed++;
          }
          h->bumpUsed = (u32)CHUNK;
        }
        if (!stickyMarks) {
          h->hasMarked = 0;
        } else {
          h->hasMarked = 1;
          h->hasOld = 1;
        }
        h->hasYoung = (buildFreeList && freed > 0) ? 1u : 0u;
        if (!buildFreeList && stickyMarks)
          withHoles.push_back(h);
        live += chunkLive;
        return freed;
      }
      // Pinned chunk slow path (~1-3 chunks total per VM)
      u32 pinMask = keepMask & ~clearMask;
      size_t chunkLive = 0, freed = 0;
      bool stillPinned = false, stillDirty = false;
      for (u32 i = 0; i < limit; i++) {
        T& o = c[i];
        u32 fl = o.flags;
        if (!(fl & liveMask)) {
          if (buildFreeList && chunkLive) {
            o.nextFree = freeList;
            freeList = &o;
            freed++;
          }
          continue;
        }
        bool marked = ((h->markBits[i >> 6] >> (i & 63u)) & 1ULL) != 0;
        if (marked || (fl & pinMask)) {
          if (fl & pinMask) {
            stillPinned = true;
            if (stickyMarks && !marked)
              h->markBits[i >> 6] |= 1ULL << (i & 63u);
          }
          if (isDirty(o, fl))
            stillDirty = true;
          if (buildFreeList && !chunkLive && i) {
            for (u32 j = 0; j < i; j++) {
              c[j].nextFree = freeList;
              freeList = &c[j];
              freed++;
            }
          }
          chunkLive++;
        } else {
          h->dirtyBits[i >> 6] &= ~(1ULL << (i & 63u));
          finalize(o);
          o.flags = 0;
          if (buildFreeList && chunkLive) {
            o.nextFree = freeList;
            freeList = &o;
            freed++;
          }
        }
      }
      if (!stickyMarks) {
        std::memset(h->markBits, 0, nWords * sizeof(u64));
        h->hasMarked = 0;
      } else {
        h->hasMarked = chunkLive > 0 ? 1u : 0u;
        h->hasOld = chunkLive > 0 ? 1u : 0u;
      }
      h->hasPinned = stillPinned ? 1u : 0u;
      live += chunkLive;
      if (chunkLive == 0) {
        if (h->hasDirty)
          std::memset(h->dirtyBits, 0, sizeof(h->dirtyBits));
        h->hasDirty = 0;
        h->bumpUsed = 0;
        h->hasOld = 0;
        h->hasYoung = 0;
        clearCards(h);
        chunkEmpty[ci] = 1;
        emptyChunks.push_back(ci);
        return CHUNK;
      }
      if (buildFreeList && limit < CHUNK) {
        for (u32 i = limit; i < CHUNK; i++) {
          c[i].flags = 0;
          c[i].nextFree = freeList;
          freeList = &c[i];
          freed++;
        }
        h->bumpUsed = (u32)CHUNK;
      }
      h->hasDirty = stillDirty ? 1u : 0u;
      h->hasYoung = (buildFreeList && freed > 0) ? 1u : 0u;
      return freed;
    }
    using FlagsT = decltype(std::declval<T&>().flags);
    size_t chunkLive = 0, freed = 0;
    bool stillDirty = false;
    for (u32 i = 0; i < limit; i++) {
      if (i + 4 < limit)
        __builtin_prefetch(&c[i + 4], 1, 0);
      T& o = c[i];
      u32 fl = o.flags;
      if (!(fl & liveMask)) {
        if (buildFreeList && chunkLive) {
          o.nextFree = freeList;
          freeList = &o;
          freed++;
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
        if (buildFreeList && !chunkLive && i) {
          for (u32 j = 0; j < i; j++) {
            c[j].nextFree = freeList;
            freeList = &c[j];
            freed++;
          }
          if constexpr (kDirtyFreeList)
            stillDirty = true;
        }
        chunkLive++;
      } else {
        finalize(o);
        o.flags = 0;
        if (buildFreeList && chunkLive) {
          o.nextFree = freeList;
          freeList = &o;
          freed++;
          if constexpr (kDirtyFreeList)
            stillDirty = true;
        }
      }
    }
    h->hasMarked = 0;
    live += chunkLive;
    if (chunkLive == 0) {
      h->hasDirty = 0;
      h->bumpUsed = 0;
      chunkEmpty[ci] = 1;
      emptyChunks.push_back(ci);
      return CHUNK;
    }
    if (buildFreeList && limit < CHUNK) {
      for (u32 i = limit; i < CHUNK; i++) {
        c[i].flags = 0;
        c[i].nextFree = freeList;
        freeList = &c[i];
        freed++;
      }
      h->bumpUsed = (u32)CHUNK;
      if constexpr (kDirtyFreeList)
        stillDirty = true;
    }
    h->hasDirty = stillDirty ? 1u : 0u;
    return freed;
  }

  template <class FinalizeFn, class DirtyFn>
  size_t sweepOneChunk(u32 liveMask, u32 keepMask, u32 clearMask, FinalizeFn&& finalize, DirtyFn&& isDirty,
                       bool buildFreeList = true, bool stickyMarks = false, bool clearDeadFlags = true) {
    if (unsweptChunks.empty())
      return 0;
    size_t ci = unsweptChunks.back();
    unsweptChunks.pop_back();
    return sweepChunk(ci, liveMask, keepMask, clearMask, std::forward<FinalizeFn>(finalize),
                      std::forward<DirtyFn>(isDirty), buildFreeList, stickyMarks, clearDeadFlags);
  }

  template <class FinalizeFn, class DirtyFn>
  void finishLazySweep(u32 liveMask, u32 keepMask, u32 clearMask, FinalizeFn&& finalize, DirtyFn&& isDirty,
                       bool buildFreeList = false, bool stickyMarks = false, bool clearDeadFlags = true) {
    while (!unsweptChunks.empty()) {
      size_t ci = unsweptChunks.back();
      unsweptChunks.pop_back();
      sweepChunk(ci, liveMask, keepMask, clearMask, std::forward<FinalizeFn>(finalize),
                 std::forward<DirtyFn>(isDirty), buildFreeList, stickyMarks, clearDeadFlags);
    }
  }

  template <class FinalizeFn, class DirtyFn>
  void sweepBumpable(u32 liveMask, u32 keepMask, u32 clearMask, FinalizeFn&& finalize, DirtyFn&& isDirty) {
    beginLazySweep();
    finishLazySweep(liveMask, keepMask, clearMask, std::forward<FinalizeFn>(finalize),
                    std::forward<DirtyFn>(isDirty), true);
  }
};

// Fixed-size bucketed bump + free-list slab allocator with next-free prefetch.
template <size_t N>
struct VmBucketPool {
  struct Slab {
    char* p;
    size_t size;
    u32 bucket;
    bool ofHeap;
  };
  std::vector<Slab> slabs;
  bool single = false;  // no memory for a slab: an element of its own then, for which the heap of malloc() can have a place
  void* freeList[N] = {};
  char* bump[N] = {};
  char* end[N] = {};

  VmBucketPool() = default;
  VmBucketPool(const VmBucketPool&) = delete;
  VmBucketPool& operator=(const VmBucketPool&) = delete;

  ~VmBucketPool() {
    for (const Slab& s : slabs)
      freeSlab(s);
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
        __builtin_prefetch(freeList[b], 1, 3);
      return s;
    }
    char* mem = addSlab(b, elemSz, slabCount);
    if (!mem)
      return nullptr;
    bump[b] = mem + elemSz;
    end[b] = mem + slabCount * elemSz;
    return mem;
  }

  inline void* allocFreeList(u32 b, size_t elemSz, size_t slabCount) {
    if (!freeList[b]) {
      char* mem = addSlab(b, elemSz, slabCount);
      if (!mem)
        return nullptr;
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

  // Gives the slabs of which every element is free back to the system. Goes through all free elements
  template <class SizeFn>
  [[gnu::noinline]] void releaseEmpty(SizeFn&& elemSize) {
    std::sort(slabs.begin(), slabs.end(), [](const Slab& a, const Slab& b) { return std::less<char*>()(a.p, b.p); });
    VmList<size_t> nFree;
    if (!nFree.reserve(slabs.size()))
      return;
    for (size_t i = 0; i < slabs.size(); i++)
      nFree.push_back(0);
    size_t at = 0;
    const auto slabOf = [&](const void* q) {
      const char* const p = (const char*)q;
      if (std::less<const char*>()(p, slabs[at].p) || !std::less<const char*>()(p, slabs[at].p + slabs[at].size))
        at = std::upper_bound(slabs.begin(), slabs.end(), p, [](const char* a, const Slab& s) { return std::less<const char*>()(a, s.p); }) - slabs.begin() - 1;
      return at;
    };
    const auto next = [](void* p) {
      std::memcpy(&p, p, sizeof(void*));
      return p;
    };
    for (size_t b = 0; b < N; b++)
      for (void* p = freeList[b]; p; p = next(p))
        nFree[slabOf(p)]++;
    bool any = false;
    for (size_t i = 0; i < slabs.size(); i++)
      any |= nFree[i] = nFree[i] == slabs[i].size / elemSize(slabs[i].bucket);
    if (!any)
      return;
    for (size_t b = 0; b < N; b++) {
      void *head = nullptr, *tail = nullptr;
      for (void *p = freeList[b], *n; p; p = n) {
        n = next(p);
        if (nFree[slabOf(p)])
          continue;
        if (tail)
          std::memcpy(tail, &p, sizeof(void*));
        else
          head = p;
        tail = p;
      }
      if (tail)
        std::memset(tail, 0, sizeof(void*));
      freeList[b] = head;
    }
    size_t w = 0;
    for (size_t i = 0; i < slabs.size(); i++)
      if (nFree[i])
        freeSlab(slabs[i]);
      else
        slabs[w++] = slabs[i];
    slabs.resize(w);
  }

  inline void freeBucket(u32 b, void* p) {
    std::memcpy(p, &freeList[b], sizeof(void*));
    freeList[b] = p;
  }

  inline void spliceFreeList(u32 b, void* head, void* tail) {
    if (!head)
      return;
    std::memcpy(tail, &freeList[b], sizeof(void*));
    freeList[b] = head;
  }

private:
  // `count` becomes the number of elements that it has
  char* addSlab(u32 b, size_t elemSz, size_t& count) {
    char* p = (char*)vmAllocChunk(count * elemSz, alignof(std::max_align_t));
    const bool ofHeap = !p && single;
    if (ofHeap) {
      count = 1;
      p = (char*)std::malloc(elemSz);
    }
    if (p)
      slabs.push_back(Slab{p, count * elemSz, b, ofHeap});
    return p;
  }
  static void freeSlab(const Slab& s) {
    if (s.ofHeap)
      std::free(s.p);
    else
      vmFreeChunk(s.p, s.size);
  }
};
