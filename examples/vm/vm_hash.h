// rivr - shared hashing, word equality, short-string cache, UTF-8, and civil calendar helpers
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include "comp/util.h"
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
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

inline u32 vmHashBytesLong(const char* s, size_t n) {
  u64 h = 0xbf58476d1ce4e5b9ULL ^ (u64)n;
  size_t i = 0;
  for (; i + 16 <= n; i += 16) {
    u64 w0, w1;
    std::memcpy(&w0, s + i, 8);
    std::memcpy(&w1, s + i + 8, 8);
    h = vmWyMix64(h ^ w0, w1 ^ 0x94d049bb133111ebULL);
  }
  u64 w0, w1;
  std::memcpy(&w0, s + n - 16, 8);
  std::memcpy(&w1, s + n - 8, 8);
  return vmFinishHash64(vmWyMix64(h ^ w0, w1 ^ 0x9e3779b97f4a7c15ULL));
}

inline u32 vmHashBytes(const char* s, size_t n) {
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
    return vmHashShort8(w, n);
  }
  if (n <= 16) {
    u64 w0, w1;
    std::memcpy(&w0, s, 8);
    std::memcpy(&w1, s + n - 8, 8);
    return vmHashShort16(w0, w1, n);
  }
  if (n <= 24) {
    u64 w0, w1, w2;
    std::memcpy(&w0, s, 8);
    std::memcpy(&w1, s + 8, 8);
    std::memcpy(&w2, s + n - 8, 8);
    return vmHashShort24(w0, w1, w2, n);
  }
  return vmHashBytesLong(s, n);
}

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

inline int vmHexVal(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

inline std::string vmHexEncode(const uint8_t* data, size_t len, bool upper = false) {
  const char* hx = upper ? "0123456789ABCDEF" : "0123456789abcdef";
  std::string out(len * 2, '\0');
  for (size_t i = 0; i < len; i++) {
    out[i * 2] = hx[data[i] >> 4];
    out[i * 2 + 1] = hx[data[i] & 15];
  }
  return out;
}

inline bool vmHexDecode(std::string_view in, std::vector<uint8_t>& out, bool strict = true) {
  if (strict && (in.size() & 1u))
    return false;
  out.clear();
  out.reserve(in.size() / 2);
  for (size_t i = 0; i + 1 < in.size(); i += 2) {
    int hi = vmHexVal(in[i]), lo = vmHexVal(in[i + 1]);
    if (hi < 0 || lo < 0) {
      if (strict)
        return false;
      break;
    }
    out.push_back((uint8_t)((hi << 4) | lo));
  }
  return true;
}

inline std::string vmBase64Encode(const uint8_t* data, size_t len, bool urlSafe = false, bool pad = true) {
  const char* tab = urlSafe ? "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"
                            : "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(((len + 2) / 3) * 4);
  size_t i = 0;
  for (; i + 2 < len; i += 3) {
    uint32_t v = ((uint32_t)data[i] << 16) | ((uint32_t)data[i + 1] << 8) | data[i + 2];
    out.push_back(tab[(v >> 18) & 63]);
    out.push_back(tab[(v >> 12) & 63]);
    out.push_back(tab[(v >> 6) & 63]);
    out.push_back(tab[v & 63]);
  }
  if (i < len) {
    uint32_t v = (uint32_t)data[i] << 16;
    if (i + 1 < len)
      v |= (uint32_t)data[i + 1] << 8;
    out.push_back(tab[(v >> 18) & 63]);
    out.push_back(tab[(v >> 12) & 63]);
    if (i + 1 < len) {
      out.push_back(tab[(v >> 6) & 63]);
      if (pad)
        out.push_back('=');
    } else if (pad) {
      out.push_back('=');
      out.push_back('=');
    }
  }
  return out;
}

inline bool vmBase64Decode(std::string_view in, std::vector<uint8_t>& out, bool strict = false) {
  static constexpr int8_t kDec[128] = {
      -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
      -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
      -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 62, -1, 62, -1, 63,
      52, 53, 54, 55, 56, 57, 58, 59, 60, 61, -1, -1, -1, -1, -1, -1,
      -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14,
      15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, -1, -1, -1, -1, 63,
      -1, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40,
      41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, -1, -1, -1, -1, -1};
  out.clear();
  out.reserve((in.size() * 3) / 4 + 3);
  uint32_t acc = 0;
  int bits = 0;
  for (char ch : in) {
    unsigned char uc = (unsigned char)ch;
    if (ch == '=')
      break;
    if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n')
      continue;
    int d = uc < 128 ? kDec[uc] : -1;
    if (d < 0) {
      if (strict)
        return false;
      continue;
    }
    acc = (acc << 6) | (uint32_t)d;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back((uint8_t)((acc >> bits) & 0xFFu));
    }
  }
  return true;
}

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
