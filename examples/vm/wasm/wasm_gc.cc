// The heap of structures and arrays of WebAssembly
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#include "wasm_gc.h"

#include <algorithm>
#include <cstdlib>

namespace rivr_wasm {

namespace {

// Sizes of cells: every 16 bytes up to 256, then four for each doubling, so that at most a fifth is unused
constexpr size_t sizeClass(size_t size) {
  if (size <= 256)
    return size ? (size - 1) / 16 : 0;
  size_t top = 256, cls = 16;
  for (; size > top * 2; top *= 2)
    cls += 4;
  return cls + (size - top - 1) / (top / 4);
}
constexpr size_t classSize(size_t cls) {
  if (cls < 16)
    return (cls + 1) * 16;
  const size_t top = size_t(256) << (cls - 16) / 4;
  return top + (cls % 4 + 1) * (top / 4);
}
static_assert(sizeClass(2048) == 27 && classSize(27) == 2048 && classSize(sizeClass(257)) == 320);

}  // namespace

// At the start of its memory, which is aligned to its size
struct GcHeap::Block {
  static constexpr size_t kMaxCells = kBlockBytes / 16;
  uint32_t cellSize, cells;
  uint32_t first;  // offset of the first cell
  uint64_t marks[kMaxCells / 64];

  GcObject* cell(uint32_t i) { return reinterpret_cast<GcObject*>(reinterpret_cast<uint8_t*>(this) + first + size_t(i) * cellSize); }
  uint32_t indexOf(uintptr_t at) const {
    return static_cast<uint32_t>((at - reinterpret_cast<uintptr_t>(this) - first) / cellSize);
  }
  bool isMarked(uint32_t i) const { return marks[i / 64] >> (i % 64) & 1; }
  bool setMark(uint32_t i) {
    const uint64_t bit = uint64_t(1) << (i % 64);
    const bool isNew = !(marks[i / 64] & bit);
    marks[i / 64] |= bit;
    return isNew;
  }
};

struct GcHeap::Large {
  void* memory = nullptr;
  size_t size = 0;
  bool isMarked = false;
};

// A free cell has no type and the next one behind that
static void*& nextFree(GcObject* cell) { return *reinterpret_cast<void**>(cell->data() - 8); }

size_t GcHeap::classOf(size_t size) { return sizeClass(size); }

GcHeap::GcHeap() {
  collect = [this] {
    begin();
    for (const Instance* i : instances)
      i->markRoots(*this);
    for (uint64_t ref : held)
      markWord(ref);
    markStack();
    finish();
  };
}

GcHeap::~GcHeap() {
  for (Cells& c : _cells)
    for (Block* b : c.blocks)
      std::free(b);
  for (auto& [at, large] : _large)
    std::free(large.memory);
}

GcObject* GcHeap::newArray(const Rtt* rtt, uint32_t length) {
  const uint64_t size = sizeof(GcObject) + uint64_t(length) * rtt->size;
  if (size > uint64_t(1) << 30)  // as in other engines: the system grants more memory than it has
    return nullptr;
  GcObject* o = allocate(rtt, static_cast<size_t>(size), length);
  if (o && size <= kMaxSmall)
    std::memset(o->data(), 0, static_cast<size_t>(size) - sizeof(GcObject));
  return o;
}

GcObject* GcHeap::allocate(const Rtt* rtt, size_t size, uint32_t length) {
  GcObject* o;
  if (size <= kMaxSmall) {
    const size_t cls = classOf(size);
    if (!_free[cls])
      refill(cls);
    o = static_cast<GcObject*>(_free[cls]);
    if (!o)
      return nullptr;
    _free[cls] = nextFree(o);
  } else {
    if (_since + size > _limit && !pauses)
      collect();
    o = allocateLarge(size);
    if (!o)
      return nullptr;
  }
  o->rtt = rtt;
  o->length = length;
  o->isWrapped = 0;
  return o;
}

GcObject* GcHeap::allocateLarge(size_t size) {
  void* memory = std::calloc(1, size + 16);
  if (!memory)
    return nullptr;
  const uintptr_t at = (reinterpret_cast<uintptr_t>(memory) + 15) & ~uintptr_t(15);
  _large[at] = Large{memory, size, false};
  _low = std::min(_low, at);
  _high = std::max(_high, at + size);
  _since += size;
  return reinterpret_cast<GcObject*>(at);
}

void GcHeap::addBlock(uintptr_t at) {
  const uintptr_t place = at / kBlockBytes, bit = place % kRegionBlocks;
  auto it = std::find_if(_regions.begin(), _regions.end(), [&](const Region& r) { return r.number == place / kRegionBlocks; });
  if (it == _regions.end())
    it = _regions.insert(it, Region{place / kRegionBlocks, std::vector<uint64_t>(kRegionBlocks / 64)});
  it->blocks[bit / 64] |= uint64_t(1) << (bit % 64);
}

// Free cells of a size: those of blocks that wait for it since the last collection, then a new block
void GcHeap::refill(size_t cls) {
  if (_since >= _limit && !pauses)
    collect();
  Cells& c = _cells[cls];
  while (c.next < c.blocks.size() && !_free[cls])
    sweep(*c.blocks[c.next++]);
  if (_free[cls])
    return;
  void* memory = std::aligned_alloc(kBlockBytes, kBlockBytes);
  if (!memory)
    return;
  Block* b = new (memory) Block;
  b->cellSize = static_cast<uint32_t>(classSize(cls));
  b->first = static_cast<uint32_t>((sizeof(Block) + 15) & ~size_t(15));
  b->cells = static_cast<uint32_t>((kBlockBytes - b->first) / b->cellSize);
  std::memset(b->marks, 0, sizeof b->marks);
  for (uint32_t i = 0; i < b->cells; i++)
    b->cell(i)->rtt = nullptr;
  const uintptr_t at = reinterpret_cast<uintptr_t>(b);
  addBlock(at);
  _low = std::min(_low, at);
  _high = std::max(_high, at + kBlockBytes);
  c.blocks.push_back(b);
  c.next = c.blocks.size();
  sweep(*b);
}

// Puts the cells without a mark on the list of free ones, which counts as their use. Those of a new block have none either
void GcHeap::sweep(Block& b) {
  void*& list = _free[classOf(b.cellSize)];
  for (uint32_t i = b.cells; i-- > 0;)
    if (!b.isMarked(i)) {
      GcObject* cell = b.cell(i);
      cell->rtt = nullptr;
      nextFree(cell) = list;
      list = cell;
      _since += b.cellSize;
    }
}

void GcHeap::begin() {
  for (size_t cls = 0; cls < kClasses; cls++) {
    Cells& c = _cells[cls];
    while (c.next < c.blocks.size())
      sweep(*c.blocks[c.next++]);
    for (Block* b : c.blocks)
      std::memset(b->marks, 0, sizeof b->marks);
  }
  for (auto& [at, large] : _large)
    large.isMarked = false;
  _live = 0;
  _isMarking = true;
}

// The object that a word points to or into, or null
GcObject* GcHeap::find(uintptr_t word, Block*& block) {
  block = nullptr;
  if (word < _low || word >= _high)
    return nullptr;
  const uintptr_t base = word & ~uintptr_t(kBlockBytes - 1);
  if (isBlock(base)) {
    Block* b = reinterpret_cast<Block*>(base);
    if (word < base + b->first)
      return nullptr;
    const uint32_t i = b->indexOf(word);
    if (i >= b->cells || !b->cell(i)->rtt)
      return nullptr;
    block = b;
    return b->cell(i);
  }
  auto it = _large.upper_bound(word);
  if (it == _large.begin())
    return nullptr;
  --it;
  return word < it->first + it->second.size ? reinterpret_cast<GcObject*>(it->first) : nullptr;
}

void GcHeap::markWord(uint64_t word) {
  if (!_isMarking)
    return;
  if (isHostRef(word)) {
    if (onHostRef)
      onHostRef(word);
    return;
  }
  Block* b = nullptr;
  GcObject* o = word <= UINTPTR_MAX ? find(static_cast<uintptr_t>(word), b) : nullptr;
  if (!o)
    return;
  if (b) {
    if (!b->setMark(b->indexOf(reinterpret_cast<uintptr_t>(o))))
      return;
    _live += b->cellSize;
  } else {
    Large& large = _large.find(reinterpret_cast<uintptr_t>(o))->second;
    if (std::exchange(large.isMarked, true))
      return;
    _live += large.size;
  }
  if (o->isWrapped && onWrapped)
    onWrapped(gcRef(o));
  if (o->rtt->hasRefs) {
    _queue.push_back(o);
    if (!_isTracing)
      trace();
  }
}

void GcHeap::mark(ValType type, uint64_t ref) {
  if (ref == REF_NULL || !_isMarking)
    return;
  if (isFuncRef(type)) {
    if (onFunc)
      onFunc(ref);
  } else if (topOf(type) == ValType::AnyRef || topOf(type) == ValType::ExternRef) {
    markWord(ref);
  }
}

void GcHeap::trace() {
  _isTracing = true;
  while (!_queue.empty()) {
    GcObject* o = _queue.back();
    _queue.pop_back();
    const Rtt& rtt = *o->rtt;
    if (rtt.kind == Rtt::Array) {
      for (uint32_t i = 0; i < o->length; i++)
        mark(rtt.fields[0].type, reinterpret_cast<const uint64_t*>(o->data())[i]);
      continue;
    }
    for (const Rtt::Field& field : rtt.fields)
      if (isRefType(field.type))
        mark(field.type, *reinterpret_cast<const uint64_t*>(reinterpret_cast<const uint8_t*>(o) + field.offset));
  }
  _isTracing = false;
}

void GcHeap::finish() {
  _isMarking = false;
  _collections++;
  for (size_t cls = 0; cls < kClasses; cls++) {
    _free[cls] = nullptr;
    _cells[cls].next = 0;
  }
  for (auto it = _large.begin(); it != _large.end();)
    if (it->second.isMarked) {
      ++it;
    } else {
      std::free(it->second.memory);
      it = _large.erase(it);
    }
  _since = 0;
  _limit = std::max(kMinLimit, _live);
}

// Reads the stack from its own frame to `outer` as words, which are not all variables of this function. The addresses of
// variables would not do: AddressSanitizer has these elsewhere
__attribute__((noinline, no_sanitize("address"))) static void markWords(GcHeap& heap, uintptr_t outer) {
  const uintptr_t inner = reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
  const uintptr_t mask = ~(sizeof(uintptr_t) - 1);
  const auto* end = reinterpret_cast<const uintptr_t*>(std::max(inner, outer) & mask);
  for (const auto* at = reinterpret_cast<const uintptr_t*>(std::min(inner, outer) & mask); at < end; at++)
    heap.markWord(*at);
}

void GcHeap::markStack() {
  const uintptr_t outer = outermostCall();
  if (!outer)
    return;
  __builtin_unwind_init();  // saves the registers that belong to the callers
  markWords(*this, outer);
  __asm__ volatile("");  // no tail call, which would drop them
}

}  // namespace rivr_wasm
