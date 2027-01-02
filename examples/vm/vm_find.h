// rivr - the search for a text in a text, for indexOf, includes, split, replace and the literals of regular expressions
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include "comp/util.h"
#include <algorithm>
#include <cstring>
#include <string_view>
#include <vector>

// Eight letters, the first one in the lowest bits on each machine
inline u64 vmLoadText8(const char* p) {
  u64 v;
  std::memcpy(&v, p, 8);
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
  v = __builtin_bswap64(v);
#endif
  return v;
}

inline u32 vmByteRarity(u8 c) {
  if (c >= 128)
    return 4;
  if ((c >= 'a' && c <= 'z') || c == ' ' || c == '"' || c == ',' || c == '.' || c == '=')
    return 0;
  return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ? 2 : 3;
}
// Where the letter of `p` is that most texts have least of
inline size_t vmRarestLetter(std::string_view p) {
  return (size_t)(std::max_element(p.begin(), p.end(), [](char x, char y) { return vmByteRarity((u8)x) < vmByteRarity((u8)y); }) - p.begin());
}

// Where `p` is in `s` for the first time, or for the last time. Linear for each input: when too many places begin like
// `p` and then differ, Knuth, Morris and Pratt's search does the rest
template <bool Last = false>
struct VmFinder {
  static constexpr size_t npos = std::string_view::npos;
  const char *s, *p;
  size_t n, m;
  size_t work = 0;

  bool isAt(size_t at) {
    if (m < 8)
      return std::memcmp(s + at, p, m) == 0;
    u64 a, b;
    std::memcpy(&a, s + at, 8);
    std::memcpy(&b, p, 8);
    if (a != b)
      return false;
    work += m;
    return std::memcmp(s + at + 8, p + 8, m - 8) == 0;
  }
  bool isTooSlow(size_t passed) const { return work > 4096 + 4 * passed; }

  size_t linear(size_t passed) const {
    const auto hay = [&](size_t i) { return Last ? s[n - 1 - i] : s[i]; };
    const auto pat = [&](size_t i) { return Last ? p[m - 1 - i] : p[i]; };
    std::vector<size_t> border(m + 1);  // of each beginning of the pattern: its longest end that is a beginning, too
    for (size_t i = 1, k = 0; i < m; border[++i] = k) {
      while (k && pat(i) != pat(k))
        k = border[k];
      k += pat(i) == pat(k);
    }
    for (size_t i = passed, k = 0; i < n; i++) {
      while (k && hay(i) != pat(k))
        k = border[k];
      if (hay(i) == pat(k) && ++k == m)
        return Last ? n - 1 - i : i + 1 - m;
    }
    return npos;
  }

  // The places [from, to), eight at a time: their first and their last letter
  size_t words(size_t from, size_t to, bool& slow) {
    constexpr u64 k01 = 0x0101010101010101u, k80 = 0x8080808080808080u;
    const u64 a = k01 * (u8)p[0], b = k01 * (u8)p[m - 1];
    const auto hits = [&](size_t i) {
      const u64 d = (vmLoadText8(s + i) ^ a) | (vmLoadText8(s + i + m - 1) ^ b);
      return (d - k01) & ~d & k80;  // the lowest one is right, one above it may be none
    };
    size_t left = to - from;
    while (left >= 8) {
      const size_t i = Last ? from + left - 8 : to - left;
      left -= 8;
      for (u64 h = hits(i); h;) {
        const u32 bit = Last ? 63u - (u32)__builtin_clzll(h) : (u32)__builtin_ctzll(h);
        h ^= (u64)1 << bit;
        const size_t at = i + (bit >> 3);
        if (isAt(at))
          return at;
        if (isTooSlow(Last ? n - m - at : at)) {
          slow = true;
          return at;
        }
      }
    }
    for (; left; left--) {
      const size_t at = Last ? from + left - 1 : to - left;
      if (s[at] == p[0] && s[at + m - 1] == p[m - 1] && isAt(at))
        return at;
    }
    return npos;
  }

  size_t find() {
    if (!m)
      return Last ? n : 0;
    if (m > n)
      return npos;
    const size_t places = n - m + 1;
    size_t near = Last ? places : std::min<size_t>(places, 256);
    bool slow = false;
    if constexpr (!Last) {
      if (m == 1) {
        const void* f = std::memchr(s, (u8)p[0], n);
        return f ? (size_t)((const char*)f - s) : npos;
      }
    }
    size_t at = words(0, near, slow);
    if (at == npos && near < places) {
      // A long text: the C library passes what has not the rarest letter of the pattern, unless the text is full of it
      const size_t rare = vmRarestLetter({p, m});
      for (size_t tries = 0, begin = near; near < places && tries * 16 <= near - begin + 256; tries++) {
        const char* f = (const char*)std::memchr(s + near + rare, (u8)p[rare], places - near);
        if (!f)
          return npos;
        near = (size_t)(f - s) - rare;
        if (isAt(near))
          return near;
        near++;
        if (isTooSlow(near))
          return linear(near);
      }
      at = words(near, places, slow);
    }
    return slow ? linear(Last ? n - m - at : at) : at;
  }
};

inline size_t vmFind(std::string_view s, std::string_view p, size_t from = 0) {
  if (from > s.size())
    return s.npos;
  const size_t at = VmFinder<>{s.data() + from, p.data(), s.size() - from, p.size()}.find();
  return at == s.npos ? at : from + at;
}
// The last place that does not begin behind `from`
inline size_t vmFindLast(std::string_view s, std::string_view p, size_t from = std::string_view::npos) {
  const size_t n = from < s.size() && p.size() < s.size() - from ? from + p.size() : s.size();
  return VmFinder<true>{s.data(), p.data(), n, p.size()}.find();
}
