// rivr - the Unicode library for the virtual machines
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <string>
#include <string_view>
#include <vector>

// A program that embeds a machine and has the library itself takes its own, so that there is one set of tables
#if __has_include("unicode/host.h")
#include "unicode/host.h"
#include "unicode/sets.h"
#else
#include "../../lib/unicode/host.h"
#include "../../lib/unicode/sets.h"
#endif

// --- Characters ---
// The one at i, which goes on to the next; U+FFFD for bytes that are none, lone halves of UTF-16 are characters
static inline uint32_t vmTakeChar(std::string_view s, size_t& i) {
  const char* p = s.data() + i;
  const uint32_t c = utf8::take_wtf(p, s.data() + s.size());
  i = (size_t)(p - s.data());
  return c == utf8::kInvalid ? utf8::kReplacement : c;
}
// Bytes from outside as text: "UTF-8 decode without BOM" of the Encoding Standard
static inline std::string vmDecodeUtf8(std::string_view bytes) {
  const size_t valid = utf8::valid_prefix(bytes.data(), bytes.size());
  std::string out(bytes.substr(0, valid));
  utf8::decode(bytes.data() + valid, bytes.size() - valid, [&](uint32_t c) { utf8::append(out, c); });
  return out;
}
// Text of a script for the world outside: U+FFFD for lone halves
static inline void vmReplaceHalves(std::string& s) { utf8::replace_halves(s.data(), s.size()); }

// --- Offsets in UTF-16 units, as scripts count, in WTF-8 text ---
using VmUtf16Pos = utf8::Place;
static inline size_t vmUtf16Len(std::string_view s) { return utf8::units(s.data(), s.size()); }
// Behind the end: {s.size(), false}
static inline VmUtf16Pos vmUtf16ToByte(std::string_view s, size_t unit) { return utf8::unit_to_byte(s.data(), s.size(), unit); }
static inline size_t vmByteToUtf16(std::string_view s, size_t byte) { return utf8::byte_to_unit(s.data(), s.size(), byte); }
static inline size_t vmUtf8Start(std::string_view s, size_t byte) { return utf8::start(s.data(), s.size(), byte); }
static inline std::string vmUtf16Between(std::string_view s, VmUtf16Pos a, VmUtf16Pos b) {
  std::string out;
  utf8::between(s.data(), s.size(), a, b, [&](const char* p, size_t n) { out.append(p, n); });
  return out;
}

// The same with a table, for many lookups in one long text, which has to stay where it is
class VmUtf16Index {
  std::vector<utf8::UnitIndex::Entry> at;
  utf8::UnitIndex index;
  VmUtf16Index(std::string_view s, size_t units) : at(utf8::UnitIndex::entries(units)), index(at.data(), s.data(), s.size(), units) {}

public:
  explicit VmUtf16Index(std::string_view s) : VmUtf16Index(s, vmUtf16Len(s)) {}
  VmUtf16Index(VmUtf16Index&&) = default;  // (the entries stay where they are)
  size_t units() const { return index.units(); }
  size_t memSize() const { return sizeof(*this) + at.capacity() * sizeof(at[0]); }
  VmUtf16Pos toByte(size_t unit) const { return index.to_byte(unit); }
  size_t toUnit(size_t byte) const { return index.to_unit(byte); }
};

// --- Halves of characters ---
static inline bool vmEndsWithHigh(std::string_view s) { return s.size() >= 3 && utf8::is_half(s.data() + s.size() - 3, 3, false); }
static inline bool vmStartsWithLow(std::string_view s) { return utf8::is_half(s.data(), s.size(), true); }
// Characters beyond U+FFFF as two halves of three bytes each
static inline std::string vmSplitSurrogates(std::string_view s) {
  std::string out;
  out.reserve(s.size() + s.size() / 4);
  const char *p = s.data(), *const end = p + s.size();
  while (p < end) {
    const char* from = p;
    while (p < end && (uint8_t)*p < 0xf0)
      p++;
    out.append(from, p);
    from = p;
    if (const uint32_t c = p < end ? utf8::take_wtf(p, end) : 0; c - 0x10000 < 0x100000) {
      utf8::append(out, 0xd800 + ((c - 0x10000) >> 10));
      utf8::append(out, 0xdc00 | (c & 0x3ff));
    } else {
      out.append(from, p);
    }
  }
  return out;
}
