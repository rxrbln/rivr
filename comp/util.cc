// rivr - basic containers, arena, string interning, diagnostics
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "util.h"
#include <cstdarg>

StrTab strtab;
Vec<SrcFile> srcFiles;

static thread_local jmp_buf* trapEnv = nullptr;
static thread_local StrBuf* trapBuf = nullptr;
static thread_local std::atomic_flag* heldLock = nullptr;  // fatal() leaves without destructors

void setFatalTrap(jmp_buf* env, StrBuf* err) {
  trapEnv = env;
  trapBuf = err;
}
void clearFatalTrap() {
  trapEnv = nullptr;
  trapBuf = nullptr;
}
jmp_buf* fatalTrapEnv() { return trapEnv; }
StrBuf* fatalTrapBuf() { return trapBuf; }

void fatal(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  if (heldLock)
    std::exchange(heldLock, nullptr)->clear(std::memory_order_release);
  if (trapEnv) {
    if (StrBuf* out = trapBuf) {
      trapBuf = nullptr;  // without memory for the text it comes here again
      char buf[512];
      int n = vsnprintf(buf, sizeof buf, fmt, ap);
      out->put("rivr: ");
      if (n > 0)
        out->put(std::string_view(buf, (size_t)n < sizeof buf ? (size_t)n : sizeof buf - 1));
      out->put('\n');
    }
    va_end(ap);
    longjmp(*trapEnv, 1);
  }
  fprintf(stderr, "rivr: ");
  vfprintf(stderr, fmt, ap);
  fputc('\n', stderr);
  va_end(ap);
  exit(1);
}

VecMem vecGrow(void* p, u32 cap, u32 c, size_t sz) {
  if (c > 0x80000000u)
    fatal("out of memory");
  // the first allocation fills a 24 to 32 byte chunk, or is the request; most that outgrow it do so again
  u32 initCap = sz >= 16 ? 2 : sz >= 8 ? 4
                           : sz >= 4   ? 6
                                       : 8;
  u64 nc = cap ? (u64)cap * (cap <= initCap ? 4 : 2) : (u64)(c > initCap ? c : initCap);
  while (nc < c)
    nc *= 2;
  if (nc > 0x80000000u)
    nc = 0x80000000u;
  if (sz && nc > SIZE_MAX / sz)
    fatal("out of memory");
  void* np = realloc(p, (size_t)nc * sz);
  if (!np)
    fatal("out of memory");
  return {np, (u32)nc};
}

VecMem smallVecGrow(void* p, const void* inl, u32 n, u32 cap, u32 c, size_t sz) {
  VecMem m = vecGrow(p == inl ? nullptr : p, cap, c, sz);
  if (p == inl && n)
    memcpy(m.p, inl, (size_t)n * sz);
  return m;
}

void smallVecGrowRaw(VecRaw* v, const void* inl, u32 c, size_t sz) {
  VecMem m = smallVecGrow(v->p, inl, v->n, v->cap, c, sz);
  v->p = m.p;
  v->cap = m.cap;
}

void smallVecPush4(VecRaw* v, const void* inl, u32 val) {
  if (v->n == v->cap)
    smallVecGrowRaw(v, inl, v->n + 1, 4);
  ((u32*)v->p)[v->n++] = val;
}

void smallVecPush8(VecRaw* v, const void* inl, u64 val) {
  if (v->n == v->cap)
    smallVecGrowRaw(v, inl, v->n + 1, 8);
  ((u64*)v->p)[v->n++] = val;
}

void smallVecPushBytes(VecRaw* v, const void* inl, const void* elem, size_t sz) {
  if (v->n == v->cap) {
    const u8* e = (const u8*)elem;
    const u8* base = (const u8*)v->p;
    bool inside = base && e >= base && e < base + (size_t)v->n * sz;
    size_t off = inside ? (size_t)(e - base) : 0;
    smallVecGrowRaw(v, inl, v->n + 1, sz);
    memcpy((u8*)v->p + (size_t)v->n * sz, inside ? (const u8*)v->p + off : e, sz);
    v->n++;
    return;
  }
  memcpy((u8*)v->p + (size_t)v->n * sz, elem, sz);
  v->n++;
}

void smallVecInsertRaw(VecRaw* v, const void* inl, u32 i, const void* elem, size_t sz) {
  const u8* e = (const u8*)elem;
  const u8* base = (const u8*)v->p;
  bool inside = base && e >= base && e < base + (size_t)v->n * sz;
  size_t off = inside ? (size_t)(e - base) : 0;
  if (v->n == v->cap)
    smallVecGrowRaw(v, inl, v->n + 1, sz);
  u8* dst = (u8*)v->p + (size_t)i * sz;
  if (i < v->n) {
    if (inside && off >= (size_t)i * sz)
      off += sz;
    memmove(dst + sz, dst, (size_t)(v->n - i) * sz);
  }
  memcpy(dst, inside ? (const u8*)v->p + off : e, sz);
  v->n++;
}

void smallVecResizeZeroRaw(VecRaw* v, const void* inl, u32 m, size_t sz) {
  if (m < v->n) {
    v->n = m;
    return;
  }
  if (m > v->cap)
    smallVecGrowRaw(v, inl, m, sz);
  if (m > v->n)
    memset((u8*)v->p + (size_t)v->n * sz, 0, (size_t)(m - v->n) * sz);
  v->n = m;
}

void vecGrowRaw(VecRaw* v, u32 c, size_t sz) {
  VecMem m = vecGrow(v->p, v->cap, c, sz);
  v->p = m.p;
  v->cap = m.cap;
}

void vecReserveRaw(VecRaw* v, u32 c, size_t sz) {
  if (c > v->cap)
    vecGrowRaw(v, c, sz);
}

void vecPushRaw(VecRaw* v, const void* elem, size_t sz) {
  const u8* e = (const u8*)elem;
  const u8* base = (const u8*)v->p;
  bool inside = base && e >= base && e < base + (size_t)v->n * sz;
  size_t off = inside ? (size_t)(e - base) : 0;
  vecGrowRaw(v, v->n + 1, sz);
  memcpy((u8*)v->p + (size_t)v->n * sz, inside ? (const u8*)v->p + off : e, sz);
  v->n++;
}

void vecPush1(VecRaw* v, u8 val) {
  if (v->n == v->cap)
    vecGrowRaw(v, v->n + 1, 1);
  ((u8*)v->p)[v->n++] = val;
}

void vecPush2(VecRaw* v, u16 val) {
  if (v->n == v->cap)
    vecGrowRaw(v, v->n + 1, 2);
  ((u16*)v->p)[v->n++] = val;
}

void vecPush4(VecRaw* v, u32 val) {
  if (v->n == v->cap)
    vecGrowRaw(v, v->n + 1, 4);
  ((u32*)v->p)[v->n++] = val;
}

void vecPush8(VecRaw* v, u64 val) {
  if (v->n == v->cap)
    vecGrowRaw(v, v->n + 1, 8);
  ((u64*)v->p)[v->n++] = val;
}

void vecPush16(VecRaw* v, const void* elem) {
  if (v->n == v->cap) {
    vecPushRaw(v, elem, 16);
    return;
  }
  memcpy((u8*)v->p + ((size_t)v->n << 4), elem, 16);
  v->n++;
}

void vecPushBytes(VecRaw* v, const void* elem, size_t sz) {
  if (v->n == v->cap) {
    vecPushRaw(v, elem, sz);
    return;
  }
  u8* dst = (u8*)v->p + (size_t)v->n * sz;
  switch (sz) {
  case 12: memcpy(dst, elem, 12); break;
  case 16: memcpy(dst, elem, 16); break;
  case 24: memcpy(dst, elem, 24); break;
  case 32: memcpy(dst, elem, 32); break;
  case 40: memcpy(dst, elem, 40); break;
  case 48: memcpy(dst, elem, 48); break;
  case 64: memcpy(dst, elem, 64); break;
  default: memcpy(dst, elem, sz); break;
  }
  v->n++;
}

void vecResetRaw(VecRaw* v) {
  free(v->p);
  v->p = nullptr;
  v->n = v->cap = 0;
}

void vecClearVecRaw(VecRaw* v) {
  VecRaw* a = (VecRaw*)v->p;
  for (u32 i = 0; i < v->n; i++)
    free(a[i].p);
  v->n = 0;
}

void vecResetVecRaw(VecRaw* v) {
  vecClearVecRaw(v);
  vecResetRaw(v);
}

void vecResizeVecRaw(VecRaw* v, u32 m) {
  VecRaw* a = (VecRaw*)v->p;
  if (m < v->n) {
    for (u32 i = m; i < v->n; i++)
      free(a[i].p);
    v->n = m;
    return;
  }
  if (m > v->cap) {
    vecGrowRaw(v, m, sizeof(VecRaw));
    a = (VecRaw*)v->p;
  }
  if (m > v->n)
    memset(a + v->n, 0, (size_t)(m - v->n) * sizeof(VecRaw));
  v->n = m;
}

void vecResizeZeroRaw(VecRaw* v, u32 m, size_t sz) {
  if (m < v->n) {
    v->n = m;
    return;
  }
  if (m > v->cap)
    vecGrowRaw(v, m, sz);
  if (m > v->n)
    memset((u8*)v->p + (size_t)v->n * sz, 0, (size_t)(m - v->n) * sz);
  v->n = m;
}

static thread_local Vec<VecRaw> idVecs[4];  // finished storage, by the words of an entry
thread_local u32 idVecStamp;

void idVecGrow(VecRaw* v, u32 m, size_t sz) {
  Vec<VecRaw>& pool = idVecs[sz / 8 - 1];
  if (!v->p && pool.n) {
    *v = pool.back();
    pool.pop();
  }
  if (m > v->n)
    vecResizeZeroRaw(v, m, sz);
}

void idVecDone(VecRaw* v, size_t sz) {
  if (v->p)
    idVecs[sz / 8 - 1].push(*v);
}

void idVecTrim() {
  const bool all = idVecStamp >> 31;  // before the stamps come around
  for (u32 k = 0; k < countof(idVecs); k++)
    for (u32 j = idVecs[k].n; j-- > 0;)
      if (VecRaw& v = idVecs[k][j]; all || v.cap > 16384 / (8 * k + 8)) {
        free(v.p);
        v = idVecs[k].back();
        idVecs[k].pop();
      }
  if (all)
    idVecStamp = 0;
}

void* vecAddZeroRaw(VecRaw* v, size_t sz) {
  if (v->n == v->cap)
    vecGrowRaw(v, v->n + 1, sz);
  void* dst = (u8*)v->p + (size_t)v->n * sz;
  memset(dst, 0, sz);
  v->n++;
  return dst;
}

void vecFill1(VecRaw* v, u8 val) {
  if (v->n)
    memset(v->p, val, v->n);
}

void vecFill2(VecRaw* v, u16 val) {
  u16* p = (u16*)v->p;
  for (u32 i = 0; i < v->n; i++)
    p[i] = val;
}

void vecFill4(VecRaw* v, u32 val) {
  u32* p = (u32*)v->p;
  for (u32 i = 0; i < v->n; i++)
    p[i] = val;
}

void vecFill8(VecRaw* v, u64 val) {
  u64* p = (u64*)v->p;
  for (u32 i = 0; i < v->n; i++)
    p[i] = val;
}

void vecAssign1(VecRaw* v, u32 m, u8 val) {
  // a large zeroed image takes no memory before its pages are written
  if (m > v->cap && !val && m <= 0x80000000u) {
    vecResetRaw(v);
    if (!(v->p = calloc(m, 1)))
      fatal("out of memory");
    v->n = v->cap = m;
    return;
  }
  if (m > v->cap)
    vecGrowRaw(v, m, 1);
  v->n = m;
  if (m)
    memset(v->p, val, m);
}

void vecAssign2(VecRaw* v, u32 m, u16 val) {
  if (m > v->cap)
    vecGrowRaw(v, m, 2);
  v->n = m;
  vecFill2(v, val);
}

void vecAssign4(VecRaw* v, u32 m, u32 val) {
  if (m > v->cap)
    vecGrowRaw(v, m, 4);
  v->n = m;
  vecFill4(v, val);
}

void vecAssign8(VecRaw* v, u32 m, u64 val) {
  if (m > v->cap)
    vecGrowRaw(v, m, 8);
  v->n = m;
  vecFill8(v, val);
}

void vecInsertRaw(VecRaw* v, u32 i, const void* elem, size_t sz) {
  const u8* e = (const u8*)elem;
  const u8* base = (const u8*)v->p;
  bool inside = base && e >= base && e < base + (size_t)v->n * sz;
  size_t off = inside ? (size_t)(e - base) : 0;
  if (v->n == v->cap)
    vecGrowRaw(v, v->n + 1, sz);
  u8* dst = (u8*)v->p + (size_t)i * sz;
  if (i < v->n) {
    if (inside && off >= (size_t)i * sz)
      off += sz;
    memmove(dst + sz, dst, (size_t)(v->n - i) * sz);
  }
  memcpy(dst, inside ? (const u8*)v->p + off : e, sz);
  v->n++;
}

void vecEraseRaw(VecRaw* v, u32 i, size_t sz) {
  u8* dst = (u8*)v->p + (size_t)i * sz;
  if (i + 1 < v->n)
    memmove(dst, dst + sz, (size_t)(v->n - i - 1) * sz);
  v->n--;
}

void trimVecRaw(VecRaw* v, size_t sz, u32 maxBytes) {
  if ((size_t)v->cap * sz > maxBytes)
    vecResetRaw(v);
}

void trimNestedVecRaw(VecRaw* v, size_t innerSz, u32 maxOuter, u32 maxInnerBytes) {
  if (v->cap > maxOuter) {
    vecResetVecRaw(v);
    return;
  }
  VecRaw* a = (VecRaw*)v->p;
  for (u32 i = 0; i < v->n; i++)
    if ((size_t)a[i].cap * innerSz > maxInnerBytes)
      vecResetRaw(&a[i]);
    else
      a[i].n = 0;
}

void trimVecs(const TrimVec* vs, u32 n, u32 maxBytes) {
  for (u32 i = 0; i < n; i++)
    trimVecRaw(vs[i].v, vs[i].sz, maxBytes);
}

void putN(Vec<u8>& b, u64 v, u32 bytes, bool be) {
  if ((u64)b.n + bytes > 0x80000000u)
    fatal("out of memory");
  b.reserve(b.n + bytes);
  setN(b.p + b.n, v, bytes, be);
  b.n += bytes;
}

void put16(Vec<u8>& b, u64 v) { putN(b, v, 2, false); }
void put32(Vec<u8>& b, u64 v) { putN(b, v, 4, false); }
void put64(Vec<u8>& b, u64 v) { putN(b, v, 8, false); }

static bool allZero(const u8* p, u32 n) {
  u8 any = 0;
  for (u32 k = 0; k < n; k++)
    any |= p[k];
  return !any;
}

void appendBytes(Vec<u8>& dst, const void* src, u32 n) {
  if (!n)
    return;
  if ((u64)dst.n + n > 0x80000000u)
    fatal("out of memory");
  dst.reserve(dst.n + n);
  // zero pages of sparse images stay untouched where fresh memory is zero
  const u32 PAGE = 4096, SPARSE = 1u << 20;
  u8* to = dst.p + dst.n;
  const u8* from = (const u8*)src;
  if (n < SPARSE)
    memcpy(to, from, n);
  else
    for (u32 k = 0, len; k < n; k += len) {
      len = n - k < PAGE ? n - k : PAGE;
      if (!allZero(from + k, len) || !allZero(to + k, len))
        memcpy(to + k, from + k, len);
    }
  dst.n += n;
}

void putStr(Vec<u8>& b, std::string_view s) {
  if (s.size() > 0x80000000u)
    fatal("out of memory");
  appendBytes(b, s.data(), (u32)s.size());
}

u32 putZStr(Vec<u8>& b, std::string_view s) {
  if (s.size() >= 0x80000000u)
    fatal("out of memory");
  u32 o = b.n;
  appendBytes(b, s.data(), (u32)s.size());
  b.push((u8)0);
  return o;
}

u32 putZStr(Vec<u8>& b, const char* s) { return putZStr(b, std::string_view(s)); }

void putPad(Vec<u8>& b, u32 n) {
  if (!n)
    return;
  if ((u64)b.n + n > 0x80000000u)
    fatal("out of memory");
  b.reserve(b.n + n);
  memset(b.p + b.n, 0, n);
  b.n += n;
}

void padTo(Vec<u8>& b, u64 n) {
  if (n > 0x80000000u)
    fatal("out of memory");
  if (b.n < n)
    putPad(b, (u32)(n - b.n));
}

// ES: the elements' size, 0 where es gives it
template <u32 ES>
static void msortRec(u8* a, u8* tmp, u32 n, u32 es, bool (*less)(const void*, const void*, void*), void* ctx) {
  if (ES)
    es = ES;
  if (n <= 16) {
    for (u32 i = 1; i < n; i++) {
      u8* ai = a + (size_t)i * es;
      if (!less(ai, ai - es, ctx))
        continue;
      memcpy(tmp, ai, es);
      u32 j = i;
      do {
        memcpy(a + (size_t)j * es, a + (size_t)(j - 1) * es, es);
        j--;
      } while (j > 0 && less(tmp, a + (size_t)(j - 1) * es, ctx));
      memcpy(a + (size_t)j * es, tmp, es);
    }
    return;
  }
  u32 h = n / 2;
  msortRec<ES>(a, tmp, h, es, less, ctx);
  msortRec<ES>(a + (size_t)h * es, tmp, n - h, es, less, ctx);
  if (!less(a + (size_t)h * es, a + (size_t)(h - 1) * es, ctx))
    return;
  u32 i = 0, j = h, k = 0;
  while (i < h && j < n) {
    u8* src = less(a + (size_t)j * es, a + (size_t)i * es, ctx) ? a + (size_t)(j++) * es : a + (size_t)(i++) * es;
    memcpy(tmp + (size_t)(k++) * es, src, es);
  }
  if (i < h) {
    memcpy(tmp + (size_t)k * es, a + (size_t)i * es, (size_t)(h - i) * es);
    k += h - i;
  }
  memcpy(a, tmp, (size_t)k * es);
}

void msortBytes(void* a, u32 n, u32 elemSize, bool (*less)(const void*, const void*, void*), void* ctx) {
  if (n < 2)
    return;
  alignas(std::max_align_t) u8 sbuf[512];
  size_t need = n <= 16 ? (size_t)elemSize : (size_t)n * elemSize;
  u8* tmp = need <= sizeof(sbuf) ? sbuf : (u8*)malloc(need);
  if (!tmp)
    fatal("out of memory");
  (elemSize == 4 ? msortRec<4> : elemSize == 8 ? msortRec<8>
                                               : msortRec<0>)((u8*)a, tmp, n, elemSize, less, ctx);
  if (tmp != sbuf)
    free(tmp);
}

SlabChunk* slabAllocSlow(SlabChunk* head, size_t hdrSize, size_t elemSize, u32 initCap, u32 maxCap) {
  u64 cap64 = head ? (u64)head->cap * 2 : (u64)initCap;
  if (cap64 > maxCap)
    cap64 = maxCap;
  if (cap64 > 0x80000000u || (elemSize && cap64 > (SIZE_MAX - hdrSize) / elemSize))
    fatal("out of memory");
  u32 cap = (u32)cap64;
  SlabChunk* c = (SlabChunk*)malloc(hdrSize + (size_t)cap * elemSize);
  if (!c)
    fatal("out of memory");
  c->next = head;
  c->n = 0;
  c->cap = cap;
  return c;
}

Arena::~Arena() { reset(); }

void Arena::reset() {
  for (u32 i = dtors.n; i-- > 0;)
    dtors[i].fn(dtors[i].obj);
  dtors.reset();
  while (head) {
    Chunk* n = head->next;
    free(head);
    head = n;
  }
}

void* Arena::alloc(size_t sz, size_t align) {
  auto allocFrom = [](Chunk* c, size_t sz, size_t align) -> void* {
    uintptr_t base = (uintptr_t)(c + 1);
    uintptr_t p = (base + c->used + align - 1) & ~(uintptr_t)(align - 1);
    if (p >= base && sz <= c->size && p - base <= c->size - sz) {
      c->used = p - base + sz;
      return (void*)p;
    }
    return nullptr;
  };
  if (head)
    if (void* p = allocFrom(head, sz, align))
      return p;
  size_t next = !head ? 4096 : head->size >= 32 * 1024 ? 64 * 1024
                                                       : head->size * 2;
  if (align > SIZE_MAX - sizeof(Chunk) || sz > SIZE_MAX - sizeof(Chunk) - align)
    fatal("out of memory");
  bool over = head && sz + align > next;
  size_t csz = sz + align > next ? sz + align : next;
  Chunk* c = (Chunk*)malloc(sizeof(Chunk) + csz);
  if (!c)
    fatal("out of memory");
  c->size = csz;
  c->used = 0;
  if (over) {
    c->next = head->next;
    head->next = c;
    return allocFrom(c, sz, align);
  }
  c->next = head;
  head = c;
  return allocFrom(c, sz, align);
}

void* Arena::copySlice(const void* p, u32 n, size_t sz, size_t align) {
  if (!n)
    return nullptr;
  if (sz && (size_t)n > SIZE_MAX / sz)
    fatal("out of memory");
  void* dst = alloc(sz * n, align);
  memcpy(dst, p, sz * n);
  return dst;
}

static u32 fnv(const char* s, u32 len) {
  u32 h = 2166136261u;
  for (u32 i = 0; i < len; i++)
    h = (h ^ (u8)s[i]) * 16777619u;
  return h;
}

static StrTab::Table* allocStrTable(u32 cap) {
  size_t bytes = offsetof(StrTab::Table, slots) + (size_t)cap * sizeof(u32);
  StrTab::Table* t = (StrTab::Table*)calloc(1, bytes);
  if (t)
    t->cap = cap;
  return t;
}

StrTab::~StrTab() {
  Table* t = curTable.load(std::memory_order_relaxed);
  while (t) {
    Table* prev = t->prev;
    free(t);
    t = prev;
  }
}

void StrTab::place(Table* t, u32 id, bool publish) {
  u32 mask = t->cap - 1;
  for (u32 i = ent(id).hash & mask;; i = (i + 1) & mask)
    if (!t->slots[i]) {
      if (publish)
        atomicStoreU32(&t->slots[i], id + 1);
      else
        t->slots[i] = id + 1;
      return;
    }
}

static inline void cpuRelax() {
#if defined(__x86_64__) || defined(__i386__)
  __builtin_ia32_pause();
#elif defined(__aarch64__)
  __asm__ volatile("yield");
#endif
}

// Sym 0 is the empty string, so it means "no name" (labels, bases) and no
// identifier is 0
Sym StrTab::intern(const char* s, u32 len) {
  if (len >= 0x80000000u)
    fatal("out of memory");
  u32 h = fnv(s, len);
  if (Table* t = curTable.load(std::memory_order_acquire)) {
    u32 mask = t->cap - 1;
    for (u32 i = h & mask;; i = (i + 1) & mask) {
      u32 id = atomicLoadU32(&t->slots[i]);
      if (!id)
        break;
      const Ent& e = ent(id - 1);
      if (e.hash == h && std::string_view(e.s, e.len) == std::string_view(s, len))
        return id - 1;
    }
  }
  while (lock.test_and_set(std::memory_order_acquire))
    cpuRelax();
  heldLock = &lock;
  struct Unlock {
    ~Unlock() { std::exchange(heldLock, nullptr)->clear(std::memory_order_release); }
  } guard;
  auto pushEnt = [&](const char* str, u32 l, u32 hash) -> u32 {
    u32 id = nEnts;
    u32 ci = id >> CHUNK_SHIFT;
    if (ci >= MAX_CHUNKS)
      fatal("out of memory");
    if (!chunks[ci])
      chunks[ci] = (Ent*)mem.alloc(sizeof(Ent) * CHUNK_SIZE, alignof(Ent));
    chunks[ci][id & (CHUNK_SIZE - 1)] = Ent{str, l, hash};
    atomicStoreU32(&nEnts, id + 1);
    return id;
  };
  Table* t = curTable.load(std::memory_order_relaxed);
  if (!t) {
    t = allocStrTable(1024);
    if (!t)
      fatal("out of memory");
    char* z = (char*)mem.alloc(1, 1);
    z[0] = 0;
    pushEnt(z, 0, fnv(z, 0));
    place(t, 0, false);
    curTable.store(t, std::memory_order_release);
  }
  u32 mask = t->cap - 1;
  for (u32 i = h & mask;; i = (i + 1) & mask) {
    u32 id = t->slots[i];
    if (!id)
      break;
    const Ent& e = ent(id - 1);
    if (e.hash == h && std::string_view(e.s, e.len) == std::string_view(s, len))
      return id - 1;
  }
  char* c = (char*)mem.alloc((size_t)len + 1, 1);
  if (len)
    memcpy(c, s, len);
  c[len] = 0;
  u32 id = pushEnt(c, len, h);
  const bool grow = (u64)nEnts * 2 > t->cap;
  Table* nt = grow && t->cap < 0x80000000u ? allocStrTable(t->cap * 2) : nullptr;
  if (grow && !nt && nEnts + 1 >= t->cap) {  // the search ends at a free slot
    atomicStoreU32(&nEnts, id);
    fatal("out of memory");
  }
  if (nt) {
    nt->prev = t;
    for (u32 k = 0; k < nEnts; k++)
      place(nt, k, false);
    curTable.store(nt, std::memory_order_release);
  } else {
    place(t, id, true);
  }
  return id;
}

Sym StrTab::internf(const char* fmt, ...) {
  char buf[256];
  va_list ap, ap2;
  va_start(ap, fmt);
  va_copy(ap2, ap);
  int n = vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  if (n < 0) {
    va_end(ap2);
    return intern("", 0);
  }
  if ((size_t)n < sizeof(buf)) {
    va_end(ap2);
    return intern(buf, (u32)n);
  }
  Vec<char> big;
  big.resize((u32)n + 1);
  vsnprintf(big.p, big.n, fmt, ap2);
  va_end(ap2);
  return intern(big.p, (u32)n);
}

const char* nthStr(const char* pool, u32 idx) {
  const char* p = pool;
  for (u32 i = 0; i < idx; i++)
    p += strlen(p) + 1;
  return p;
}

StrBuf& StrBuf::put(std::string_view s) {
  if (!s.empty()) {
    if (s.size() > 0x80000000u || (u64)buf.n + s.size() + 1 > 0x80000000u)
      fatal("out of memory");
    u32 nn = buf.n + (u32)s.size();
    if (nn + 1 > buf.cap)
      buf.grow(nn + 1);
    memcpy(buf.p + buf.n, s.data(), s.size());
    buf.n = nn;
    buf.p[nn] = 0;
  }
  return *this;
}

StrBuf& StrBuf::put(const char* s) {
  return s ? put(std::string_view(s)) : *this;
}

StrBuf& StrBuf::put(char c) {
  if ((u64)buf.n + 2 > 0x80000000u)
    fatal("out of memory");
  if (buf.n + 2 > buf.cap)
    buf.grow(buf.n + 2);
  buf.p[buf.n++] = c;
  buf.p[buf.n] = 0;
  return *this;
}

StrBuf& StrBuf::putU64(u64 v) {
  char tmp[24];
  u32 i = sizeof(tmp);
  do {
    tmp[--i] = (char)('0' + v % 10);
    v /= 10;
  } while (v);
  return put(std::string_view(tmp + i, sizeof(tmp) - i));
}

StrBuf& StrBuf::putN(char c, u32 n) {
  if (n) {
    if ((u64)buf.n + n + 1 > 0x80000000u)
      fatal("out of memory");
    u32 nn = buf.n + n;
    if (nn + 1 > buf.cap)
      buf.grow(nn + 1);
    memset(buf.p + buf.n, c, n);
    buf.n = nn;
    buf.p[nn] = 0;
  }
  return *this;
}
