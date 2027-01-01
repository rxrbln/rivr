// The heap of structures and arrays of WebAssembly
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Objects stay where they are. Small ones lie in blocks with cells of one size, others alone. A collection marks from
// what the owner of the heap names and from every word of the stack that could be a reference, then frees block by block
// as new objects need the cells.
#pragma once

#include "wasm.h"

#include <map>

namespace rivr_wasm {

// The start of a structure, whose fields follow, or of an array
struct GcObject {
  const Rtt* rtt;  // null: a free cell
#if UINTPTR_MAX < 0xFFFFFFFFFFFFFFFFULL
  uint32_t pad0;
#endif
  uint32_t length;  // offset 8: of an array
  uint32_t isWrapped;  // the host has an object for it, see onWrapped
  uint8_t* data() { return reinterpret_cast<uint8_t*>(this + 1); }
};
static_assert(sizeof(GcObject) == 16);
static_assert(offsetof(GcObject, length) == 8);

inline GcObject* gcObject(uint64_t ref) { return reinterpret_cast<GcObject*>(static_cast<uintptr_t>(ref)); }
inline uint64_t gcRef(const GcObject* o) { return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(o)); }

class GcHeap {
public:
  GcHeap();
  ~GcHeap();
  GcHeap(const GcHeap&) = delete;
  GcHeap& operator=(const GcHeap&) = delete;

  // Null if there is no memory. The fields of a structure have no values yet, elements of an array are 0
  GcObject* newStruct(const Rtt* rtt) { return allocate(rtt, rtt->size, 0); }
  // For compiled code: of each class of sizes the first free cell, which has the next one behind its type
  void** freeCells() { return _free; }
  static constexpr size_t kMaxSmall = 2048;
  static size_t classOf(size_t size);
  GcObject* newArray(const Rtt* rtt, uint32_t length);

  // Runs a collection: marks everything that is in use with mark(), between begin() and finish(). By default that is
  // what the instances and the stack refer to
  std::function<void()> collect;
  std::function<void(uint64_t)> onHostRef, onFunc;  // told of references that are no objects of this heap
  std::function<void(uint64_t)> onWrapped;          // told of objects in use with isWrapped

  void begin();  // what follows has no effect outside of a collection
  void mark(ValType type, uint64_t ref);
  void markWord(uint64_t word);  // which may be a reference or anything else
  void markStack();              // from here to the outermost call of WebAssembly
  void finish();

  std::vector<uint64_t> held;  // references that code of the host holds outside of that part of the stack
  std::vector<Instance*> instances;
  uint32_t pauses = 0;  // no collection begins meanwhile
  size_t collections() const { return _collections; }
  size_t liveBytes() const { return _live + _since; }

private:
  struct Block;
  struct Large;
  static constexpr size_t kBlockBytes = 64 * 1024, kMinLimit = size_t(32) << 20;

  GcObject* allocate(const Rtt* rtt, size_t size, uint32_t length);
  void refill(size_t cls);
  GcObject* allocateLarge(size_t size);
  void sweep(Block& b);
  void trace();
  GcObject* find(uintptr_t word, Block*& block);

  static constexpr size_t kClasses = 32;
  void* _free[kClasses] = {};
  struct Cells {
    std::vector<Block*> blocks;
    size_t next = 0;  // the first block that was not swept since the last collection
  };
  Cells _cells[kClasses];
  // Which addresses are those of blocks: a bit for each place of one, in regions of 4 GB, of which there are few
  static constexpr uintptr_t kRegionBlocks = 1 << 16;
  struct Region {
    uintptr_t number;
    std::vector<uint64_t> blocks;
  };
  std::vector<Region> _regions;
  bool isBlock(uintptr_t at) const {
    const uintptr_t place = at / kBlockBytes, bit = place % kRegionBlocks;
    for (const Region& r : _regions)
      if (r.number == place / kRegionBlocks)
        return r.blocks[bit / 64] >> (bit % 64) & 1;
    return false;
  }
  void addBlock(uintptr_t at);
  uintptr_t _low = UINTPTR_MAX, _high = 0;
  std::map<uintptr_t, Large> _large;
  std::vector<GcObject*> _queue;
  size_t _since = 0, _live = 0, _limit = kMinLimit, _collections = 0;
  bool _isMarking = false, _isTracing = false;
};

}  // namespace rivr_wasm
