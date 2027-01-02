// rivr - shared hashing, word equality, short-string cache, UTF-8, and civil calendar helpers
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include "comp/util.h"
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Fast overlapping 64-bit word equality for short/medium strings.
inline bool vmStrBytesEqLong(const char* a, const char* b, size_t len) {
  return std::memcmp(a, b, len) == 0;
}

inline bool vmStrBytesEq(const char* a, const char* b, size_t len) {
  if (len <= 8) {
    if (len >= 4) {
      u32 a0, b0, a1, b1;
      std::memcpy(&a0, a, 4);
      std::memcpy(&b0, b, 4);
      std::memcpy(&a1, a + len - 4, 4);
      std::memcpy(&b1, b + len - 4, 4);
      return a0 == b0 && a1 == b1;
    }
    if (len >= 2) {
      u16 a0, b0;
      std::memcpy(&a0, a, 2);
      std::memcpy(&b0, b, 2);
      return a0 == b0 && a[len - 1] == b[len - 1];
    }
    return len == 0 || a[0] == b[0];
  }
  if (len <= 16) {
    u64 a0, b0, a1, b1;
    std::memcpy(&a0, a, 8);
    std::memcpy(&b0, b, 8);
    std::memcpy(&a1, a + len - 8, 8);
    std::memcpy(&b1, b + len - 8, 8);
    return a0 == b0 && a1 == b1;
  }
  if (len <= 24) {
    u64 a0, b0, a1, b1, a2, b2;
    std::memcpy(&a0, a, 8);
    std::memcpy(&b0, b, 8);
    std::memcpy(&a1, a + 8, 8);
    std::memcpy(&b1, b + 8, 8);
    std::memcpy(&a2, a + len - 8, 8);
    std::memcpy(&b2, b + len - 8, 8);
    return a0 == b0 && a1 == b1 && a2 == b2;
  }
  return vmStrBytesEqLong(a, b, len);
}

// 128-bit wyhash-style mixer (public-domain Wang Yi mix).
inline u64 vmWyMix64(u64 a, u64 b) {
#if defined(__SIZEOF_INT128__)
  __uint128_t r = (__uint128_t)a * (__uint128_t)b;
  return (u64)r ^ (u64)(r >> 64);
#else
  u64 x = a ^ b;
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  return x ^ (x >> 31);
#endif
}

inline u32 vmFinishHash64(u64 x) {
  u32 r = (u32)(x ^ (x >> 32));
  return r ? r : 1u;
}

inline u32 vmHashShort8(u64 w, size_t len) {
  return vmFinishHash64(vmWyMix64(w ^ (0xbf58476d1ce4e5b9ULL + (u64)len), 0x94d049bb133111ebULL));
}

inline u32 vmHashShort16(u64 w0, u64 w1, size_t len) {
  return vmFinishHash64(vmWyMix64(w0 ^ (0xbf58476d1ce4e5b9ULL + (u64)len), w1 ^ 0x94d049bb133111ebULL));
}

inline u32 vmHashShort24(u64 w0, u64 w1, u64 w2, size_t len) {
  u64 h = vmWyMix64(w0 ^ (0xbf58476d1ce4e5b9ULL + (u64)len), w1 ^ 0x94d049bb133111ebULL);
  return vmFinishHash64(vmWyMix64(h ^ w2, 0x9e3779b97f4a7c15ULL));
}

inline u64 vmHashBytes64Long(const char* s, size_t n) {
  u64 h = 0xbf58476d1ce4e5b9ULL ^ (u64)n;
  for (size_t i = 0; i + 16 <= n; i += 16) {
    u64 w0, w1;
    std::memcpy(&w0, s + i, 8);
    std::memcpy(&w1, s + i + 8, 8);
    h = vmWyMix64(h ^ w0, w1 ^ 0x94d049bb133111ebULL);
  }
  u64 w0, w1;
  std::memcpy(&w0, s + n - 16, 8);
  std::memcpy(&w1, s + n - 8, 8);
  return vmWyMix64(h ^ w0, w1 ^ 0x9e3779b97f4a7c15ULL);
}

inline u64 vmHashBytes64(const char* s, size_t n) {
  if (n <= 8) {
    u64 w = 0;
    if (n >= 4) {
      u32 a0, a1;
      std::memcpy(&a0, s, 4);
      std::memcpy(&a1, s + n - 4, 4);
      w = (u64)a0 | ((u64)a1 << 32);
    } else if (n >= 2) {
      u16 a0;
      std::memcpy(&a0, s, 2);
      w = (u64)a0 | ((u64)(uint8_t)s[n - 1] << 16);
    } else if (n == 1) {
      w = (uint8_t)s[0];
    }
    return vmWyMix64(w ^ (0xbf58476d1ce4e5b9ULL + (u64)n), 0x94d049bb133111ebULL);
  }
  if (n <= 16) {
    u64 w0, w1;
    std::memcpy(&w0, s, 8);
    std::memcpy(&w1, s + n - 8, 8);
    return vmWyMix64(w0 ^ (0xbf58476d1ce4e5b9ULL + (u64)n), w1 ^ 0x94d049bb133111ebULL);
  }
  if (n <= 24) {
    u64 w0, w1, w2;
    std::memcpy(&w0, s, 8);
    std::memcpy(&w1, s + 8, 8);
    std::memcpy(&w2, s + n - 8, 8);
    u64 h = vmWyMix64(w0 ^ (0xbf58476d1ce4e5b9ULL + (u64)n), w1 ^ 0x94d049bb133111ebULL);
    return vmWyMix64(h ^ w2, 0x9e3779b97f4a7c15ULL);
  }
  return vmHashBytes64Long(s, n);
}

inline u32 vmHashBytesLong(const char* s, size_t n) { return vmFinishHash64(vmHashBytes64Long(s, n)); }

inline u32 vmHashBytes(const char* s, size_t n) { return vmFinishHash64(vmHashBytes64(s, n)); }

// Endian-neutral byte packing for 1..7-byte short strings matching the JIT's 8-byte unaligned load + mask/shift.
inline u64 vmLoadSmallBytes(const char* p, size_t n) {
  u64 w = 0;
  if (n >= 4) {
    u32 w0 = 0, w1 = 0;
    std::memcpy(&w0, p, 4);
    std::memcpy(&w1, p + n - 4, 4);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    w = ((u64)w0 << ((n - 4u) * 8u)) | (u64)w1;
#else
    w = (u64)w0 | ((u64)w1 << ((n - 4u) * 8u));
#endif
  } else if (n > 0) {
    const uint8_t* b = reinterpret_cast<const uint8_t*>(p);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    w = (u64)b[0];
    if (n >= 2)
      w = (w << 8) | (u64)b[1];
    if (n == 3)
      w = (w << 8) | (u64)b[2];
#else
    w = (u64)b[0];
    if (n >= 2)
      w |= (u64)b[1] << 8;
    if (n == 3)
      w |= (u64)b[2] << 16;
#endif
  }
  return w;
}

inline u64 vmCombineSmallBytes(u64 wa, size_t na, u64 wb, size_t nb) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
  (void)na;
  return (wa << (nb * 8u)) | wb;
#else
  (void)nb;
  return wa | (wb << (na * 8u));
#endif
}

inline u64 vmShortStrKey(const char* p, size_t n) { return vmLoadSmallBytes(p, n) | ((u64)n << 56); }

// Direct-mapped short-string slice cache (power-of-two size, cleared on GC sweep).
template <class Entry, u32 BITS = 13>
struct VmDirectCache {
  static constexpr u32 kBits = BITS;
  static constexpr size_t kSize = size_t(1) << BITS;
  static constexpr u32 kMask = (u32)(kSize - 1);
  Entry entries[kSize] = {};

  void clear() { std::memset(entries, 0, sizeof(entries)); }
  Entry& at(u32 h) { return entries[h & kMask]; }
  const Entry& at(u32 h) const { return entries[h & kMask]; }
};

// Fixed 16-byte entry short-string cache (shared layout for JIT inline probe on 64-bit and 32-bit targets).
template <class T, u32 BITS = 13>
struct VmShortStrCache {
  struct Entry {
    u64 key;
    T* val;
#if UINTPTR_MAX <= 0xFFFFFFFFu
    u32 pad32;
#endif
  };
  static_assert(sizeof(Entry) == 16 && offsetof(Entry, key) == 0 && offsetof(Entry, val) == 8,
                "VmShortStrCache::Entry must be 16 bytes");
  static constexpr u32 kBits = BITS;
  static constexpr size_t kSize = size_t(1) << BITS;
  static constexpr u64 kMul = 0x9e3779b97f4a7c15ULL;
  Entry entries[kSize] = {};

  static inline size_t indexOf(u64 key) { return (size_t)((key * kMul) >> (64u - BITS)); }
  void clear() { std::memset(entries, 0, sizeof(entries)); }
  Entry& atKey(u64 key) { return entries[indexOf(key)]; }
  const Entry& atKey(u64 key) const { return entries[indexOf(key)]; }
  T* lookup(u64 key) const {
    const Entry& e = entries[indexOf(key)];
    return e.key == key ? e.val : nullptr;
  }
  void put(u64 key, T* v) { entries[indexOf(key)] = {key, v}; }
};

// Shared UTF-8 helpers (supports both strict Unicode and Lua 5.4 lax up to 0x7FFFFFFF).
inline u32 vmUtf8SeqLen(uint8_t lead) {
  if (lead < 0x80)
    return 1;
  if ((lead & 0xE0) == 0xC0)
    return 2;
  if ((lead & 0xF0) == 0xE0)
    return 3;
  if ((lead & 0xF8) == 0xF0)
    return 4;
  return 1;
}

// Lua's utf8 library counts up to 2^31, which lib/unicode does not: these two stay for it
inline bool vmUtf8Encode(u32 cp, std::string& out, bool lax = false) {
  if (cp < 0x80) {
    out.push_back((char)cp);
    return true;
  }
  if (cp < 0x800) {
    out.push_back((char)(0xC0 | (cp >> 6)));
    out.push_back((char)(0x80 | (cp & 0x3F)));
    return true;
  }
  if (cp < 0x10000) {
    if (!lax && cp >= 0xD800 && cp <= 0xDFFF)
      return false;
    out.push_back((char)(0xE0 | (cp >> 12)));
    out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back((char)(0x80 | (cp & 0x3F)));
    return true;
  }
  if (cp <= 0x10FFFF || (lax && cp < 0x200000)) {
    out.push_back((char)(0xF0 | (cp >> 18)));
    out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back((char)(0x80 | (cp & 0x3F)));
    return true;
  }
  if (lax && cp < 0x4000000) {
    out.push_back((char)(0xF8 | (cp >> 24)));
    out.push_back((char)(0x80 | ((cp >> 18) & 0x3F)));
    out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back((char)(0x80 | (cp & 0x3F)));
    return true;
  }
  if (lax && cp <= 0x7FFFFFFFu) {
    out.push_back((char)(0xFC | (cp >> 30)));
    out.push_back((char)(0x80 | ((cp >> 24) & 0x3F)));
    out.push_back((char)(0x80 | ((cp >> 18) & 0x3F)));
    out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back((char)(0x80 | (cp & 0x3F)));
    return true;
  }
  return false;
}

inline bool vmUtf8Decode(const char* s, size_t len, size_t pos, u32& cp, size_t& nextPos, bool lax = false) {
  if (pos >= len)
    return false;
  uint8_t c0 = (uint8_t)s[pos];
  if (c0 < 0x80) {
    cp = c0;
    nextPos = pos + 1;
    return true;
  }
  u32 need = 0, minCp = 0, res = 0;
  if ((c0 & 0xE0) == 0xC0) {
    need = 2;
    minCp = 0x80;
    res = c0 & 0x1F;
  } else if ((c0 & 0xF0) == 0xE0) {
    need = 3;
    minCp = 0x800;
    res = c0 & 0x0F;
  } else if ((c0 & 0xF8) == 0xF0) {
    need = 4;
    minCp = 0x10000;
    res = c0 & 0x07;
  } else if (lax && (c0 & 0xFC) == 0xF8) {
    need = 5;
    minCp = 0x200000;
    res = c0 & 0x03;
  } else if (lax && (c0 & 0xFE) == 0xFC) {
    need = 6;
    minCp = 0x4000000;
    res = c0 & 0x01;
  } else {
    return false;
  }
  if (pos + need > len)
    return false;
  for (u32 i = 1; i < need; i++) {
    uint8_t ci = (uint8_t)s[pos + i];
    if ((ci & 0xC0) != 0x80)
      return false;
    res = (res << 6) | (ci & 0x3F);
  }
  if (res < minCp)
    return false;
  if (!lax && (res > 0x10FFFF || (res >= 0xD800 && res <= 0xDFFF)))
    return false;
  cp = res;
  nextPos = pos + need;
  return true;
}

// Howard Hinnant proleptic Gregorian civil calendar algorithms (days since 1970-01-01).
inline int64_t vmDaysFromCivil(int64_t y, int32_t m, int32_t d) {
  y -= (m <= 2);
  int64_t era = (y >= 0 ? y : y - 399) / 400;
  uint64_t yoe = (uint64_t)(y - era * 400);
  uint64_t doy = (153ULL * (uint64_t)(m + (m > 2 ? -3 : 9)) + 2ULL) / 5ULL + (uint64_t)d - 1ULL;
  uint64_t doe = yoe * 365ULL + yoe / 4ULL - yoe / 100ULL + doy;
  return era * 146097LL + (int64_t)doe - 719468LL;
}

inline void vmCivilFromDays(int64_t z, int32_t& yOut, int32_t& mOut, int32_t& dOut) {
  z += 719468LL;
  int64_t era = (z >= 0 ? z : z - 146096LL) / 146097LL;
  uint64_t doe = (uint64_t)(z - era * 146097LL);
  uint64_t yoe = (doe - doe / 1460ULL + doe / 36524ULL - doe / 146096ULL) / 365ULL;
  int64_t y = (int64_t)yoe + era * 400LL;
  uint64_t doy = doe - (365ULL * yoe + yoe / 4ULL - yoe / 100ULL);
  uint64_t mp = (5ULL * doy + 2ULL) / 153ULL;
  uint64_t d = doy - (153ULL * mp + 2ULL) / 5ULL + 1ULL;
  uint64_t m = mp + (mp < 10ULL ? 3ULL : -9ULL);
  y += (m <= 2ULL);
  yOut = (int32_t)y;
  mOut = (int32_t)m;
  dOut = (int32_t)d;
}

// Fast 2-digit-per-division integer formatting (V8/HotSpot kDigits200 technique).
inline void vmAppendU64(uint64_t u, std::string& out) {
  static constexpr char kDigs[201] =
      "0001020304050607080910111213141516171819202122232425262728293031323334353637383940414243444546474849"
      "5051525354555657585960616263646566676869707172737475767778798081828384858687888990919293949596979899";
  char buf[24];
  char* p = buf + sizeof(buf);
  while (u >= 100) {
    uint64_t q = u / 100;
    size_t r = (size_t)(u - q * 100) * 2;
    u = q;
    *--p = kDigs[r + 1];
    *--p = kDigs[r];
  }
  if (u < 10) {
    *--p = (char)('0' + u);
  } else {
    size_t r = (size_t)u * 2;
    *--p = kDigs[r + 1];
    *--p = kDigs[r];
  }
  out.append(p, (size_t)(buf + sizeof(buf) - p));
}

inline void vmAppendInt64(int64_t x, std::string& out) {
  if (x < 0) {
    out.push_back('-');
    vmAppendU64((uint64_t)(-(x + 1)) + 1ULL, out);
  } else {
    vmAppendU64((uint64_t)x, out);
  }
}

[[gnu::noinline]] inline std::string vmI64Str(int64_t x) {
  std::string s;
  vmAppendInt64(x, s);
  return s;
}

[[gnu::noinline]] inline std::string vmU64Str(uint64_t x) {
  std::string s;
  vmAppendU64(x, s);
  return s;
}

// Compact flat associative array for small per-BB maps (0 allocs when empty, no per-node mallocs).
template <class K, class V>
struct VmFlatMap {
  std::vector<std::pair<K, V>> d;
  bool empty() const { return d.empty(); }
  size_t size() const { return d.size(); }
  void clear() { d.clear(); }
  auto begin() { return d.begin(); }
  auto end() { return d.end(); }
  auto begin() const { return d.begin(); }
  auto end() const { return d.end(); }
  auto find(const K& k) {
    for (auto it = d.begin(); it != d.end(); ++it)
      if (it->first == k)
        return it;
    return d.end();
  }
  auto find(const K& k) const {
    for (auto it = d.begin(); it != d.end(); ++it)
      if (it->first == k)
        return it;
    return d.end();
  }
  size_t count(const K& k) const { return find(k) != d.end() ? 1u : 0u; }
  V& at(const K& k) { return find(k)->second; }
  const V& at(const K& k) const { return find(k)->second; }
  V& operator[](const K& k) {
    if (auto it = find(k); it != d.end())
      return it->second;
    d.emplace_back(k, V{});
    return d.back().second;
  }
  auto erase(typename std::vector<std::pair<K, V>>::iterator it) { return d.erase(it); }
};

// Zero-tombstone Knuth Algorithm-R open-addressed string intern table with 16-bit hash tag in upper bits.
template <class StrT>
struct VmStrInternTraits {
  static const char* data(const StrT* s) { return s->ptr; }
  static size_t len(const StrT* s) { return s->len; }
  static u32 hash(const StrT* s) { return s->hash; }
};

template <class StrT, class Traits = VmStrInternTraits<StrT>>
struct VmStrInternTable {
  static constexpr u64 kPtrMask = 0x0000FFFFFFFFFFFFULL;
  u64* buckets = nullptr;
  size_t cap = 0;
  size_t count = 0;

  static inline u64 pack(StrT* ls) { return (u64)(uintptr_t)ls | ((u64)(Traits::hash(ls) >> 16) << 48); }
  static inline StrT* unpack(u64 e) { return reinterpret_cast<StrT*>((uintptr_t)(e & kPtrMask)); }

  ~VmStrInternTable() { std::free(buckets); }
  void clear() {
    std::free(buckets);
    buckets = nullptr;
    cap = count = 0;
  }
  void grow(size_t newCap) {
    u64* nb = (u64*)std::calloc(newCap, sizeof(u64));
    size_t mask = newCap - 1;
    for (size_t i = 0; i < cap; i++) {
      u64 e = buckets[i];
      if (!e)
        continue;
      size_t slot = Traits::hash(unpack(e)) & mask;
      while (nb[slot])
        slot = (slot + 1) & mask;
      nb[slot] = e;
    }
    std::free(buckets);
    buckets = nb;
    cap = newCap;
  }
#if defined(__GNUC__) || defined(__clang__)
  __attribute__((always_inline))
#endif
  inline StrT* find(const char* p, size_t len, u32 h, size_t* outSlot = nullptr) const {
    if (!cap) {
      if (outSlot)
        *outSlot = 0;
      return nullptr;
    }
    size_t mask = cap - 1;
    size_t slot = h & mask;
    u64 tag = (u64)(h >> 16) << 48;
    for (;;) {
      u64 e = buckets[slot];
      if (!e) {
        if (outSlot)
          *outSlot = slot;
        return nullptr;
      }
      if ((e & ~kPtrMask) == tag) {
        StrT* ls = unpack(e);
        if (Traits::hash(ls) == h && Traits::len(ls) == len && vmStrBytesEq(Traits::data(ls), p, len))
          return ls;
      }
      slot = (slot + 1) & mask;
    }
  }
  void insertAt(StrT* ls, size_t slot) {
    if ((count + 1) * 2 >= cap) {
      grow(cap ? cap * 2 : 256);
      size_t mask = cap - 1;
      slot = Traits::hash(ls) & mask;
      while (buckets[slot])
        slot = (slot + 1) & mask;
    }
    buckets[slot] = pack(ls);
    count++;
  }
  void insert(StrT* ls) {
    if ((count + 1) * 2 >= cap)
      grow(cap ? cap * 2 : 256);
    size_t mask = cap - 1;
    size_t slot = Traits::hash(ls) & mask;
    while (buckets[slot])
      slot = (slot + 1) & mask;
    buckets[slot] = pack(ls);
    count++;
  }
  // Knuth Algorithm R backward-shift deletion (no tombstones)
  void erase(StrT* ls) {
    if (!cap)
      return;
    size_t mask = cap - 1;
    size_t i = Traits::hash(ls) & mask;
    u64 target = pack(ls);
    while (buckets[i] && buckets[i] != target)
      i = (i + 1) & mask;
    if (!buckets[i])
      return;
    size_t j = i;
    for (;;) {
      j = (j + 1) & mask;
      u64 curE = buckets[j];
      if (!curE) {
        buckets[i] = 0;
        break;
      }
      size_t ideal = Traits::hash(unpack(curE)) & mask;
      if (((j - ideal) & mask) >= ((j - i) & mask)) {
        buckets[i] = curE;
        i = j;
      }
    }
    count--;
  }
};

// IEEE-754 binary16 (half-precision float) conversions with round-to-nearest-even.
inline double vmF16ToF64(uint16_t h) {
  uint32_t s = (h >> 15) & 1u, e = (h >> 10) & 31u, m = h & 1023u;
  double v = 0.0;
  if (e == 0)
    v = std::ldexp((double)m, -24);
  else if (e == 31)
    v = m ? std::nan("") : INFINITY;
  else
    v = std::ldexp((double)(1024u + m), (int)e - 25);
  return s ? -v : v;
}

inline uint16_t vmF64ToF16(double d) {
  if (std::isnan(d))
    return 0x7e00u;
  uint64_t bits = 0;
  std::memcpy(&bits, &d, 8);
  uint16_t sign = (uint16_t)((bits >> 48) & 0x8000u);
  double a = std::fabs(d);
  if (a == 0.0)
    return sign;
  if (std::isinf(a) || a >= 65520.0)
    return sign | 0x7c00u;
  int exp = 0;
  double frac = std::frexp(a, &exp);  // a = frac * 2^exp, frac in [0.5, 1)
  int he = exp + 14;
  if (he <= 0) {
    double scaled = std::ldexp(a, 24);
    uint32_t mant = (uint32_t)std::nearbyint(scaled);
    return (uint16_t)(sign | (mant >= 1024u ? 0x0400u : mant));
  }
  double scaled = frac * 2048.0;
  uint32_t mant = (uint32_t)std::nearbyint(scaled);
  if (mant >= 2048u) {
    mant >>= 1;
    he++;
  }
  if (he >= 31)
    return sign | 0x7c00u;
  return (uint16_t)(sign | ((uint32_t)he << 10) | (mant & 1023u));
}

// Compact small-inline (<=8 linear search, 0 allocs) + flat open-addressed u32->u32 map
struct VmSmallU32Map {
  static constexpr u32 EMPTY = ~0u, TOMB = ~1u, SMALL = 8;
  struct KV {
    u32 k, v;
  };
  KV sm[SMALL] = {};
  std::vector<KV> tbl;
  u32 count = 0, used = 0;

  static inline u32 hashU32(u32 k) {
    k = (k ^ (k >> 16)) * 0x45d9f3bu;
    return k ^ (k >> 16);
  }
  void rehash(size_t ncap) {
    std::vector<KV> nt(ncap, KV{EMPTY, 0});
    size_t mask = ncap - 1;
    u32 nused = 0;
    if (tbl.empty()) {
      for (u32 i = 0; i < count; i++) {
        size_t p = hashU32(sm[i].k) & mask;
        while (nt[p].k != EMPTY)
          p = (p + 1) & mask;
        nt[p] = sm[i];
        nused++;
      }
    } else {
      for (const KV& e : tbl) {
        if (e.k >= TOMB)
          continue;
        size_t p = hashU32(e.k) & mask;
        while (nt[p].k != EMPTY)
          p = (p + 1) & mask;
        nt[p] = e;
        nused++;
      }
    }
    tbl = std::move(nt);
    used = nused;
  }
  inline u32 find(u32 k) const {
    if (tbl.empty()) {
      for (u32 i = 0; i < count; i++)
        if (sm[i].k == k)
          return sm[i].v;
      return EMPTY;
    }
    size_t mask = tbl.size() - 1;
    size_t p = hashU32(k) & mask;
    for (;;) {
      u32 tk = tbl[p].k;
      if (tk == k)
        return tbl[p].v;
      if (tk == EMPTY)
        return EMPTY;
      p = (p + 1) & mask;
    }
  }
  inline bool has(u32 k) const { return find(k) != EMPTY; }
  void set(u32 k, u32 v) {
    if (tbl.empty()) {
      for (u32 i = 0; i < count; i++) {
        if (sm[i].k == k) {
          sm[i].v = v;
          return;
        }
      }
      if (count < SMALL) {
        sm[count++] = KV{k, v};
        return;
      }
      rehash(32);
    } else if ((used + 1) * 3 >= tbl.size() * 2) {
      rehash(count * 3 >= tbl.size() ? tbl.size() * 2 : tbl.size());
    }
    size_t mask = tbl.size() - 1;
    size_t p = hashU32(k) & mask, tomb = SIZE_MAX;
    for (;;) {
      u32 tk = tbl[p].k;
      if (tk == k) {
        tbl[p].v = v;
        return;
      }
      if (tk == EMPTY) {
        size_t dst = tomb != SIZE_MAX ? tomb : p;
        if (tomb == SIZE_MAX)
          used++;
        tbl[dst] = KV{k, v};
        count++;
        return;
      }
      if (tk == TOMB && tomb == SIZE_MAX)
        tomb = p;
      p = (p + 1) & mask;
    }
  }
  bool erase(u32 k) {
    if (tbl.empty()) {
      for (u32 i = 0; i < count; i++) {
        if (sm[i].k == k) {
          sm[i] = sm[--count];
          return true;
        }
      }
      return false;
    }
    size_t mask = tbl.size() - 1;
    size_t p = hashU32(k) & mask;
    for (;;) {
      u32 tk = tbl[p].k;
      if (tk == k) {
        tbl[p].k = TOMB;
        count--;
        return true;
      }
      if (tk == EMPTY)
        return false;
      p = (p + 1) & mask;
    }
  }
  void clear() {
    tbl.clear();
    count = used = 0;
  }
  template <class Fn>
  void forEachVal(Fn&& fn) const {
    if (tbl.empty()) {
      for (u32 i = 0; i < count; i++)
        fn(sm[i].v);
    } else {
      for (const KV& e : tbl)
        if (e.k < TOMB)
          fn(e.v);
    }
  }
};

// Fast exact non-negative integer & power-of-2 fmod, falling back to std::fmod.
inline double vmFastFmod(double a, double b) {
  if (__builtin_expect(b > 0.0 && a >= 0.0 && !std::signbit(a) && a < 4503599627370496.0, 1)) {
    int64_t bi = (int64_t)b;
    if ((double)bi == b) {
      int64_t ai = (int64_t)a;
      if ((double)ai == a)
        return (double)((bi & (bi - 1)) == 0 ? (ai & (bi - 1)) : (ai % bi));
    }
  }
  if (__builtin_expect(b > 0.0 && std::isfinite(a), 1)) {
    uint64_t bb = 0;
    std::memcpy(&bb, &b, 8);
    uint64_t bexp = bb >> 52;
    if ((bb & 0x000FFFFFFFFFFFFFULL) == 0 && bexp > 0 && bexp < 2047) {
      double q = a / b;
      double r = a - std::trunc(q) * b;
      return (r == 0.0 && std::signbit(a)) ? -0.0 : r;
    }
  }
  return std::fmod(a, b);
}

// pow() without the call where the result is exact or rounded only once, so that it is the same everywhere
inline double vmFastPow(double a, double b) {
  if (b == 0.5 && a >= 0.0)
    return a == 0.0 ? 0.0 : std::sqrt(a);
  if (b == 2.0)
    return a * a;
  if (a == 0.0 && b > 0.0 && !std::signbit(a))
    return 0.0;
  if (a > 0.0 && a < 9007199254740992.0 && a == (double)(int64_t)a && b >= 1.0 && b <= 1024.0) {
    int n = (int)b;
    if ((double)n == b) {
      double r = 1.0, base = a;
      while (n > 0) {
        if (n & 1)
          r *= base;
        n >>= 1;
        if (n)
          base *= base;
      }
      // Without a rounding on the way, or a power of two
      if (r <= 9007199254740992.0 || ((uint64_t)a & ((uint64_t)a - 1)) == 0)
        return r;
    }
  }
  return std::pow(a, b);
}

// Number::exponentiate of ECMA-262, also Math.pow() of Java: other than in C, 1 to the power of NaN or infinity is NaN
inline double vmPowNaN(double a, double b) {
  if (!std::isfinite(b) && (b != b || a == 1.0 || a == -1.0))
    return std::nan("");
  return vmFastPow(a, b);
}

// ECMA-262 ToInt32 / Lua bit.tobit exact 32-bit modular conversion.
inline int32_t vmToInt32(double d) {
  if (d >= -2147483648.0 && d <= 2147483647.0)
    return (int32_t)d;
  if (d > 2147483647.0 && d <= 4294967295.0)
    return (int32_t)(uint32_t)d;
  if (!std::isfinite(d))
    return 0;
  double t = std::fmod(std::trunc(d), 4294967296.0);
  return (int32_t)(uint32_t)(t < 0.0 ? t + 4294967296.0 : t);
}

// Clinger exact fast-path decimal parser (up to 15 significant digits, <= 15 frac digits, 0 allocs).
// When consumed == nullptr, requires the entire [d, d + n) slice to be consumed.
inline bool vmFastParseDecimal(const char* d, size_t n, double& out, size_t* consumed = nullptr,
                               bool allowLeadingPlus = true) {
  size_t p = 0;
  if (p >= n)
    return false;
  bool neg = false;
  if (d[p] == '-') {
    neg = true;
    p++;
  } else if (allowLeadingPlus && d[p] == '+') {
    p++;
  }
  if (p >= n || (unsigned)(d[p] - '0') >= 10u)
    return false;
  if (consumed && d[p] == '0' && p + 1 < n && (unsigned)(d[p + 1] - '0') < 10u)
    return false;
  int64_t val = 0;
  u32 sig = 0;
  while (p < n && (unsigned)(d[p] - '0') < 10u && sig < 15) {
    val = val * 10 + (d[p++] - '0');
    sig++;
  }
  if (p == n || (consumed && d[p] != '.' && d[p] != 'e' && d[p] != 'E' && (unsigned)(d[p] - '0') >= 10u)) {
    if (consumed)
      *consumed = p;
    out = neg ? -(double)val : (double)val;
    return true;
  }
  if (p < n && d[p] == '.' && sig < 15) {
    size_t p2 = p + 1;
    u32 frac = 0;
    while (p2 < n && (unsigned)(d[p2] - '0') < 10u && sig < 15) {
      val = val * 10 + (d[p2++] - '0');
      sig++;
      frac++;
    }
    if (frac > 0 &&
        (p2 == n || (consumed && d[p2] != 'e' && d[p2] != 'E' && (unsigned)(d[p2] - '0') >= 10u))) {
      static constexpr double kPow10[16] = {
          1.0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15};
      if (consumed)
        *consumed = p2;
      double dv = (double)val / kPow10[frac];
      out = neg ? -dv : dv;
      return true;
    }
  }
  return false;
}
