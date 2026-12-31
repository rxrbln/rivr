// Offsets of UTF-16 code units in UTF-8 text, for scripts and DOM ranges that count in units.
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Lone surrogates are three bytes (WTF-8); a character beyond U+FFFF has four bytes and counts as two units.
// In text that is not valid every byte but 80..BF begins a character, and those from F0 on count as two units.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

static inline bool vmUtf8Cont(char c) { return ((uint8_t)c & 0xc0) == 0x80; }

// Units that begin in n bytes
static inline size_t vmUtf16Count(const char* p, size_t n) {
  size_t units = 0, i = 0;
  for (; i + 8 <= n; i += 8) {
    uint64_t w;
    std::memcpy(&w, p + i, 8);
    constexpr uint64_t k1 = 0x0101010101010101ULL;
    const uint64_t cont = (w >> 7) & ~(w >> 6) & k1, four = (w >> 7) & (w >> 6) & (w >> 5) & (w >> 4) & k1;
    units += 8 - (size_t)__builtin_popcountll(cont) + (size_t)__builtin_popcountll(four);
  }
  for (; i < n; i++)
    units += (size_t)!vmUtf8Cont(p[i]) + ((uint8_t)p[i] >= 0xf0);
  return units;
}
static inline size_t vmUtf16Len(std::string_view s) { return vmUtf16Count(s.data(), s.size()); }

struct VmUtf16Pos {
  size_t byte = 0;   // where the character begins that holds the unit
  bool low = false;  // the unit is its second half
};

// From a character that begins at `byte` on, which is unit 0
static inline VmUtf16Pos vmUtf16Walk(std::string_view s, size_t byte, size_t unit) {
  const char* p = s.data();
  while (unit >= 16 && byte + 8 <= s.size()) {
    unit -= vmUtf16Count(p + byte, 8);
    byte += 8;
  }
  // The eight bytes may have ended within a character that is counted already
  while (byte < s.size() && vmUtf8Cont(p[byte]))
    byte++;
  while (unit > 0 && byte < s.size()) {
    if ((uint8_t)p[byte] >= 0xf0 && --unit == 0)
      return {byte, true};
    unit--;
    do
      byte++;
    while (byte < s.size() && vmUtf8Cont(p[byte]));
  }
  return {byte, false};
}
// Behind the end: {s.size(), false}
static inline VmUtf16Pos vmUtf16ToByte(std::string_view s, size_t unit) { return vmUtf16Walk(s, 0, unit); }

// Start of the character that holds the byte
static inline size_t vmUtf8Start(std::string_view s, size_t byte) {
  if (byte >= s.size())
    return s.size();
  while (byte > 0 && vmUtf8Cont(s[byte]))
    byte--;
  return byte;
}
static inline size_t vmByteToUtf16(std::string_view s, size_t byte) { return vmUtf16Count(s.data(), vmUtf8Start(s, byte)); }

// The same with a table, for many lookups in one long text
class VmUtf16Index {
  static constexpr size_t kStep = 256;
  std::vector<uint32_t> at;  // for every kStep units: where the character begins
  std::vector<uint8_t> low;  // and whether the unit is its second half
  size_t total = 0;

public:
  explicit VmUtf16Index(std::string_view s) {
    at.reserve(s.size() / kStep + 1);
    low.reserve(s.size() / kStep + 1);
    VmUtf16Pos p;
    for (size_t unit = 0;; unit += kStep) {
      at.push_back((uint32_t)p.byte);
      low.push_back(p.low);
      const VmUtf16Pos q = vmUtf16Walk(s, p.byte, kStep + p.low);
      if (q.byte >= s.size()) {
        total = unit + vmUtf16Count(s.data() + p.byte, s.size() - p.byte) - p.low;
        return;
      }
      p = q;
    }
  }
  size_t units() const { return total; }
  size_t memSize() const { return sizeof(*this) + at.capacity() * 5; }
  VmUtf16Pos toByte(std::string_view s, size_t unit) const {
    if (unit >= total)
      return {s.size(), false};
    const size_t k = unit / kStep;
    return vmUtf16Walk(s, at[k], unit % kStep + low[k]);
  }
  size_t toUnit(std::string_view s, size_t byte) const {
    byte = vmUtf8Start(s, byte);
    if (byte >= s.size())
      return total;
    size_t k = 0, end = at.size();
    while (end - k > 1) {
      const size_t mid = k + (end - k) / 2;
      (at[mid] <= byte ? k : end) = mid;
    }
    return k * kStep + vmUtf16Count(s.data() + at[k], byte - at[k]) - low[k];
  }
};

static inline bool vmIsSurrogateAt(const char* p, uint8_t lo, uint8_t hi) {
  return (uint8_t)p[0] == 0xed && (uint8_t)p[1] >= lo && (uint8_t)p[1] <= hi;
}
static inline bool vmEndsWithHigh(std::string_view s) { return s.size() >= 3 && vmIsSurrogateAt(s.data() + s.size() - 3, 0xa0, 0xaf); }
static inline bool vmStartsWithLow(std::string_view s) { return s.size() >= 3 && vmIsSurrogateAt(s.data(), 0xb0, 0xbf); }

// The two halves of three bytes each as one character of four
static inline void vmJoinPair(const char* p, char out[4]) {
  const uint32_t hi = ((uint32_t)(p[1] & 0x0f) << 6) | (uint32_t)(p[2] & 0x3f), lo = ((uint32_t)(p[4] & 0x0f) << 6) | (uint32_t)(p[5] & 0x3f);
  const uint32_t c = 0x10000 + (hi << 10 | lo);
  out[0] = (char)(0xf0 | c >> 18);
  out[1] = (char)(0x80 | (c >> 12 & 63));
  out[2] = (char)(0x80 | (c >> 6 & 63));
  out[3] = (char)(0x80 | (c & 63));
}
// The character at `byte` as two halves; U+FFFD twice if it is not one of four bytes
static inline void vmSplitPair(std::string_view s, size_t byte, char out[6]) {
  const char* p = s.data() + byte;
  if (s.size() - byte < 4 || !vmUtf8Cont(p[1]) || !vmUtf8Cont(p[2]) || !vmUtf8Cont(p[3])) {
    std::memcpy(out, "\xef\xbf\xbd\xef\xbf\xbd", 6);
    return;
  }
  const uint32_t c = ((uint32_t)(p[0] & 7) << 18 | (uint32_t)(p[1] & 63) << 12 | (uint32_t)(p[2] & 63) << 6 | (uint32_t)(p[3] & 63)) - 0x10000;
  const uint32_t hi = c >> 10 & 0x3ff, lo = c & 0x3ff;
  out[0] = out[3] = (char)0xed;
  out[1] = (char)(0xa0 | hi >> 6);
  out[2] = (char)(0x80 | (hi & 63));
  out[4] = (char)(0xb0 | lo >> 6);
  out[5] = (char)(0x80 | (lo & 63));
}

// Joins halves that have come to stand next to each other, in place; returns the new length
static inline size_t vmJoinSurrogates(char* s, size_t n) {
  size_t w = 0, r = 0;
  for (size_t i = 0; i + 6 <= n;) {
    const char* p = (const char*)std::memchr(s + i, 0xed, n - i - 5);
    if (!p)
      break;
    i = (size_t)(p - s);
    if (!vmIsSurrogateAt(p, 0xa0, 0xaf) || !vmIsSurrogateAt(p + 3, 0xb0, 0xbf)) {
      i++;
      continue;
    }
    char c[4];
    vmJoinPair(p, c);
    std::memmove(s + w, s + r, i - r);
    w += i - r;
    std::memcpy(s + w, c, 4);
    w += 4;
    r = i += 6;
  }
  if (r)
    std::memmove(s + w, s + r, n - r);
  return w + n - r;
}
static inline void vmJoinSurrogates(std::string& s) { s.resize(vmJoinSurrogates(s.data(), s.size())); }

// Characters beyond U+FFFF as two halves of three bytes each
static inline std::string vmSplitSurrogates(std::string_view s) {
  std::string out;
  out.reserve(s.size() + s.size() / 4);
  for (size_t i = 0; i < s.size();) {
    size_t n = i;
    while (n < s.size() && (uint8_t)s[n] < 0xf0)
      n++;
    out.append(s.data() + i, n - i);
    if (n == s.size())
      break;
    char h[6];
    vmSplitPair(s, n, h);
    out.append(h, 6);
    i = n + 1;
    while (i < s.size() && vmUtf8Cont(s[i]))
      i++;
  }
  return out;
}

// Each lone surrogate becomes U+FFFD, for everything that leaves the program
static inline std::string vmToWellFormed(std::string_view s) {
  std::string out(s);
  vmJoinSurrogates(out);
  for (size_t i = 0; i + 3 <= out.size(); i++)
    if (vmIsSurrogateAt(out.data() + i, 0xa0, 0xbf))
      std::memcpy(&out[i], "\xef\xbf\xbd", 3);
  return out;
}

// The text between two offsets, as the functions above give them
static inline std::string vmUtf16Between(std::string_view s, VmUtf16Pos a, VmUtf16Pos b) {
  std::string out;
  char h[6];
  if (a.byte > b.byte || (a.byte == b.byte && a.low >= b.low))
    return out;
  size_t from = a.byte;
  if (a.low) {
    vmSplitPair(s, from, h);
    out.assign(h + 3, 3);
    do
      from++;
    while (from < b.byte && vmUtf8Cont(s[from]));
  }
  out.append(s.data() + from, b.byte - from);
  if (b.low) {
    vmSplitPair(s, b.byte, h);
    out.append(h, 3);
  }
  return out;
}
// Units [from, to); cuts a character in two if the offsets ask for it
static inline std::string vmUtf16Slice(std::string_view s, size_t from, size_t to) {
  if (to <= from)
    return {};
  const VmUtf16Pos a = vmUtf16ToByte(s, from);
  return vmUtf16Between(s, a, vmUtf16Walk(s, a.byte, to - from + a.low));
}
