// rivr - case mapping and normalization of whole texts by the tables of vm_unicode.h
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// The texts are WTF-8, lone surrogates and bytes that are not valid stay as they are.
#pragma once

#include "js_regexp.h"

// Rules of a language: 't' for Turkish and Azerbaijani, 'l' for Lithuanian, otherwise 0
static char uniCaseLang(std::string_view tag) {
  const std::string_view l = tag.substr(0, tag.find_first_of("-_"));
  auto is = [&](const char* k) { return l.size() == 2 && (l[0] | 32) == k[0] && (l[1] | 32) == k[1]; };
  return is("tr") || is("az") ? 't' : is("lt") ? 'l' : 0;
}

template <u32 Set>
static bool uniInSet(u32 c) {
  static std::once_flag once;
  static const ReCharSet* set;
  std::call_once(once, [] { set = new ReCharSet(uniSet(Set)); });
  return set->has(c);
}

static u32 uniCcc(u32 c) {
  if (c < 0x300)
    return 0;
  auto it = std::upper_bound(std::begin(kUniCcc), std::end(kUniCcc), c, [](u32 v, const UniCccRun& e) { return v < e.lo; });
  return it == std::begin(kUniCcc) || c - it[-1].lo >= it[-1].count ? 0 : it[-1].ccc;
}

// Walks over the characters of a text
struct UniWalk {
  std::string_view s;
  size_t at = 0;
  u32 n = 0;
  bool more() const { return at < s.size(); }
  u32 next() {
    const u8* p = (const u8*)s.data() + at;
    n = reCharLen(p, (const u8*)s.data() + s.size());
    at += n;
    return n == 1 && *p > 127 ? ~0u : reCharAt(p, n);
  }
  std::string_view last() const { return s.substr(at - n, n); }
};

// What follows: a mark above the letter before the next one of class 0; `dot`: it has to be U+0307
static bool uniMoreAbove(UniWalk w, bool dot, size_t* at = nullptr) {
  while (w.more()) {
    const u32 c = w.next(), k = uniCcc(c);
    if (dot && c == 0x307) {
      if (at)
        *at = w.at - w.n;
      return true;
    }
    if (k == 230 && !dot)
      return true;
    if (k == 0 || k == 230)
      return false;
  }
  return false;
}

static void uniPut(std::string& out, u32 c) { vmUtf8Encode(c, out, true); }

template <size_t N, size_t M>
static void uniPutCase(std::string& out, u32 c, std::string_view raw, const UniCaseRun (&simple)[N], const UniCaseFull (&full)[M]) {
  if (c == ~0u) {
    out += raw;
  } else if (const UniCaseFull* f = uniCaseFull(full, c)) {
    for (u32 to : f->to)
      if (to)
        uniPut(out, to);
  } else {
    uniPut(out, uniCase(simple, c));
  }
}

static std::string uniUpper(std::string_view s, char lang = 0) {
  std::string out;
  out.reserve(s.size() + s.size() / 8);
  bool softDot = false;  // the letter before has a dot that goes with capitals
  for (UniWalk w{s}; w.more();) {
    const u32 c = w.next();
    if (lang == 't' && c == 'i') {
      uniPut(out, 0x130);
      continue;
    }
    if (lang == 'l') {
      if (softDot && c == 0x307) {
        softDot = false;
        continue;
      }
      if (const u32 k = c == ~0u ? 0 : uniCcc(c); k == 0 || k == 230)
        softDot = k == 0 && c != ~0u && uniInSet<kUniSoftDotted>(c);
    }
    if (c < 128)
      out += (char)(c >= 'a' && c <= 'z' ? c - 32 : c);
    else
      uniPutCase(out, c, w.last(), kUniUpper, kUniUpperFull);
  }
  return out;
}

static std::string uniLower(std::string_view s, char lang = 0) {
  std::string out;
  out.reserve(s.size() + s.size() / 8);
  size_t skip = std::string::npos;  // a dot above that is part of a letter before
  bool cased = false;               // the word has a letter before this place
  for (UniWalk w{s}; w.more();) {
    const u32 c = w.next();
    const bool wasCased = cased;
    if (c < 128 ? (c | 32) >= 'a' && (c | 32) <= 'z' : c != ~0u && uniInSet<kUniCased>(c))
      cased = true;
    else if (cased)
      cased = c != ~0u && uniInSet<kUniCaseIgnorable>(c);
    if (w.at - w.n == skip)
      continue;
    if (lang == 't') {
      if (c == 'I') {
        const bool dot = uniMoreAbove(w, true, &skip);
        dot ? uniPut(out, 'i') : uniPut(out, 0x131);
        continue;
      }
      if (c == 0x130) {
        out += 'i';
        continue;
      }
    } else if (lang == 'l') {
      const u32 mark = c == 0xcc ? 0x300 : c == 0xcd ? 0x301 : c == 0x128 ? 0x303 : 0;
      if (mark || ((c == 'I' || c == 'J' || c == 0x12e) && uniMoreAbove(w, false))) {
        uniPut(out, mark ? 'i' : uniCase(kUniLower, c));
        uniPut(out, 0x307);
        if (mark)
          uniPut(out, mark);
        continue;
      }
    }
    if (c < 128) {
      out += (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
    } else if (c == 0x3a3) {
      bool follows = false;
      for (UniWalk f = w; wasCased && f.more();) {
        const u32 d = f.next();
        if (d == ~0u || (follows = uniInSet<kUniCased>(d)) || !uniInSet<kUniCaseIgnorable>(d))
          break;
      }
      uniPut(out, wasCased && !follows ? 0x3c2 : 0x3c3);
    } else {
      uniPutCase(out, c, w.last(), kUniLower, kUniLowerFull);
    }
  }
  return out;
}

// --- Normalization, UAX #15 ---
static constexpr u32 kHangulS = 0xac00, kHangulL = 0x1100, kHangulV = 0x1161, kHangulT = 0x11a7;

static u32 uniComposePair(u32 a, u32 b) {
  if (a - kHangulL < 19 && b - kHangulV < 21)
    return kHangulS + ((a - kHangulL) * 21 + (b - kHangulV)) * 28;
  if (a - kHangulS < 11172 && (a - kHangulS) % 28 == 0 && b - kHangulT - 1 < 27)
    return a + (b - kHangulT);
  auto it = std::lower_bound(std::begin(kUniCompose), std::end(kUniCompose), std::pair<u32, u32>{a, b},
                             [](const UniCompose& e, const std::pair<u32, u32>& v) { return e.a != v.first ? e.a < v.first : e.b < v.second; });
  return it != std::end(kUniCompose) && it->a == a && it->b == b ? it->to : 0;
}

static std::string uniNormalize(std::string_view s, bool compat, bool compose) {
  std::string out;
  struct Ch {
    u32 c, ccc;
    std::string_view raw;  // bytes that are no character
  };
  std::vector<Ch> part;  // up to the next character that nothing before can change
  auto flush = [&] {
    for (size_t i = 0, k; i < part.size(); i = k + 1) {
      for (k = i; k < part.size() && part[k].ccc;)
        k++;
      std::stable_sort(part.begin() + (ptrdiff_t)i, part.begin() + (ptrdiff_t)k, [](const Ch& a, const Ch& b) { return a.ccc < b.ccc; });
    }
    size_t w = 0;
    if (compose) {
      size_t starter = std::string::npos;
      u32 lastCcc = 0;
      for (const Ch ch : part) {
        if (starter != std::string::npos && ch.c != ~0u && (lastCcc < ch.ccc || (lastCcc == 0 && w == starter + 1)))
          if (const u32 to = uniComposePair(part[starter].c, ch.c)) {
            part[starter].c = to;
            continue;
          }
        if (ch.ccc == 0)
          starter = ch.c == ~0u ? std::string::npos : w;
        lastCcc = ch.ccc;
        part[w++] = ch;
      }
      part.resize(w);
    }
    for (const Ch& ch : part)
      ch.c == ~0u ? (void)(out += ch.raw) : uniPut(out, ch.c);
    part.clear();
  };
  auto put = [&](u32 c) { part.push_back({c, uniCcc(c), {}}); };
  out.reserve(s.size() + s.size() / 8);
  for (UniWalk w{s}; w.more();) {
    if ((u8)s[w.at] < 128) {
      // ASCII takes nothing from the text before and changes only by a mark that follows
      flush();
      size_t e = w.at + 1;
      while (e < s.size() && (u8)s[e] < 128)
        e++;
      out.append(s, w.at, e - 1 - w.at);
      put((u8)s[e - 1]);
      w.at = e;
      continue;
    }
    const u32 c = w.next();
    if (c == ~0u) {
      part.push_back({c, 0, w.last()});
      continue;
    }
    if (c - kHangulS < 11172) {
      const u32 i = c - kHangulS;
      put(kHangulL + i / 588);
      put(kHangulV + i % 588 / 28);
      if (i % 28)
        put(kHangulT + i % 28);
      continue;
    }
    auto it = std::lower_bound(std::begin(kUniDecomp), std::end(kUniDecomp), c, [](const UniDecomp& e, u32 v) { return e.cp < v; });
    if (it == std::end(kUniDecomp) || it->cp != c) {
      put(c);
      continue;
    }
    const uint32_t* to = kUniDecompTo + (compat ? it->koff : it->off);
    for (u32 i = 0; i < (compat ? it->kn : it->n); i++)
      put(to[i]);
  }
  flush();
  return out;
}
