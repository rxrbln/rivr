// rivr - regular expressions of JavaScript: parser, character sets, backtracking matcher, input for vm_regex_jit.h
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// The text is WTF-8. One sequence of bytes is one character: with /u and /v a code point, otherwise a UTF-16 unit, for
// which the caller splits the characters beyond U+FFFF into their two halves of three bytes each.
#pragma once

#include "vm_crypto.h"
#include "vm_hash.h"
#include "vm_regex_jit.h"
#include "vm_text.h"
#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

static constexpr u32 kUniMax = 0x10ffff;

// A set of characters: ranges, sorted and not touching each other
struct CpSet {
  std::vector<std::pair<u32, u32>> r;

  CpSet() = default;
  CpSet(std::initializer_list<std::pair<u32, u32>> l) : r(l) {}
  bool has(u32 c) const {
    auto it = std::upper_bound(r.begin(), r.end(), c, [](u32 v, const auto& e) { return v < e.first; });
    return it != r.begin() && c <= (it - 1)->second;
  }
  bool hasAll(u32 lo, u32 hi) const {
    auto it = std::upper_bound(r.begin(), r.end(), lo, [](u32 v, const auto& e) { return v < e.first; });
    return it != r.begin() && hi <= (it - 1)->second;
  }
  bool hasAny(u32 lo, u32 hi) const {
    auto it = std::upper_bound(r.begin(), r.end(), hi, [](u32 v, const auto& e) { return v < e.first; });
    return it != r.begin() && lo <= (it - 1)->second;
  }
  void add(u32 lo, u32 hi) { r.push_back({lo, hi}); }
  void add(const CpSet& o) { r.insert(r.end(), o.r.begin(), o.r.end()); }
  void norm() {
    std::sort(r.begin(), r.end());
    size_t n = 0;
    for (const auto& e : r)
      if (n && e.first <= r[n - 1].second + 1)
        r[n - 1].second = std::max(r[n - 1].second, e.second);
      else
        r[n++] = e;
    r.resize(n);
  }
  CpSet inverted() const {
    CpSet o;
    u32 at = 0;
    for (const auto& e : r) {
      if (e.first > at)
        o.add(at, e.first - 1);
      at = e.second + 1;
    }
    if (at <= kUniMax)
      o.add(at, kUniMax);
    return o;
  }
  CpSet common(const CpSet& b) const {
    CpSet o;
    for (size_t i = 0, k = 0; i < r.size() && k < b.r.size();) {
      const u32 lo = std::max(r[i].first, b.r[k].first), hi = std::min(r[i].second, b.r[k].second);
      if (lo <= hi)
        o.add(lo, hi);
      r[i].second < b.r[k].second ? i++ : k++;
    }
    return o;
  }
  CpSet without(const CpSet& b) const { return common(b.inverted()); }
  bool single() const { return r.size() == 1 && r[0].first == r[0].second; }
};

static bool addUniSet(utf8::Set set, CpSet& out) {
  utf8::each(set, [&](u32 lo, u32 hi) { out.add(lo, hi); });
  return (bool)set;
}
// \p{name} or \p{name=value} as ECMA-262 has them, false if there is no such property
static bool uniProperty(std::string_view name, CpSet& out) {
  const size_t eq = name.find('=');
  if (eq == name.npos)
    return addUniSet(utf8::property_set(name.data(), name.size()), out) || addUniSet(utf8::category_set(name.data(), name.size()), out);
  const std::string_view k = name.substr(0, eq), v = name.substr(eq + 1);
  if (k == "General_Category" || k == "gc")
    return addUniSet(utf8::category_set(v.data(), v.size()), out);
  const bool ext = k == "Script_Extensions" || k == "scx";
  return (ext || k == "Script" || k == "sc") && addUniSet(utf8::script_set(v.data(), v.size(), ext), out);
}

// Canonicalize() of ECMA-262: simple case folding with /u and /v, otherwise toUpperCase() where that is one unit
static u32 reCanon(u32 c, bool uni) {
  if (c < 128)
    return uni ? (c >= 'A' && c <= 'Z' ? c + 32 : c) : (c >= 'a' && c <= 'z' ? c - 32 : c);
  if (uni)
    return utf8::simple_fold(c);
  u32 to[3];
  return c > 0xffff || utf8::full_upper(c, to) != 1 || to[0] < 128 || to[0] > 0xffff ? c : to[0];
}

// The characters that are equal to others without regard to case, sorted by what they become
struct ReCaseTab {
  std::vector<std::pair<u32, u32>> e;
};
static const ReCaseTab& reCaseTab(bool uni) {
  static std::once_flag once[2];
  static ReCaseTab* tab[2];
  std::call_once(once[uni], [uni] {
    auto* t = new ReCaseTab();
    auto put = [&](u32 c, u32 to) {
      if (c != to) {
        t->e.push_back({to, c});
        t->e.push_back({to, to});
      }
    };
    if (uni)
      utf8::each_fold(put);
    else
      for (u32 c = 0; c < 0x10000; c++)
        put(c, reCanon(c, false));
    std::sort(t->e.begin(), t->e.end());
    t->e.erase(std::unique(t->e.begin(), t->e.end()), t->e.end());
    size_t n = 0;
    for (size_t i = 0, j; i < t->e.size(); i = j) {
      for (j = i + 1; j < t->e.size() && t->e[j].first == t->e[i].first;)
        j++;
      for (size_t k = i; j - i > 1 && k < j; k++)
        t->e[n++] = t->e[k];
    }
    t->e.resize(n);
    tab[uni] = t;
  });
  return *tab[uni];
}

// Adds what is equal to a character of the set without regard to case
static void reCloseCase(CpSet& s, bool uni) {
  const auto& e = reCaseTab(uni).e;
  CpSet more;
  u64 total = 0;
  for (const auto& [lo, hi] : s.r)
    total += hi - lo + 1;
  if (total <= 64) {
    for (const auto& [lo, hi] : s.r)
      for (u32 c = lo; c <= hi; c++) {
        const u32 k = reCanon(c, uni);
        for (auto it = std::lower_bound(e.begin(), e.end(), std::pair<u32, u32>{k, 0}); it != e.end() && it->first == k; ++it)
          more.add(it->second, it->second);
      }
  } else {
    for (size_t i = 0, j; i < e.size(); i = j) {
      size_t in = 0;
      for (j = i; j < e.size() && e[j].first == e[i].first; j++)
        in += s.has(e[j].second);
      for (size_t k = i; in && in < j - i && k < j; k++)
        more.add(e[k].second, e[k].second);
    }
  }
  if (!more.r.empty()) {
    s.add(more);
    s.norm();
  }
}

// The character at p, which goes on to the next one; U+FFFD for bytes that are none
static inline u32 reTakeChar(const u8*& p, const u8* end) {
  const char* q = (const char*)p;
  const u32 c = utf8::take_wtf(q, (const char*)end);
  p = (const u8*)q;
  return c == utf8::kInvalid ? utf8::kReplacement : c;
}
static inline u32 reCharLen(const u8* p, const u8* end) {
  const u8* q = p;
  reTakeChar(q, end);
  return (u32)(q - p);
}

// A set prepared for matching: by the first byte where that decides, below U+0800 by a bit, otherwise by the ranges
struct ReCharSet {
  CpSet s;
  uint64_t full[4] = {0, 0, 0, 0}, part[4] = {0, 0, 0, 0};
  uint64_t low[32];
  std::vector<uint64_t> dense;  // from `base` on, where the ranges beyond U+0800 lie close together
  u32 base = 0;
  bool below = false, above = false;  // what holds before and behind them

  explicit ReCharSet(CpSet set) : s(std::move(set)) {
    memset(low, 0, sizeof(low));
    for (const auto& [lo, hi] : s.r)
      if (lo < 0x800)
        setBits(low, lo, std::min(hi, 0x7ffu));
    full[0] = low[0];
    full[1] = low[1];
    for (u32 b = 0xc2; b < 0xf5; b++) {
      const u32 lo = b < 0xe0   ? (b & 31) << 6
                     : b < 0xf0 ? std::max((b & 15) << 12, 0x800u)
                                : std::max((b & 7) << 18, 0x10000u);
      const u32 hi = b < 0xe0 ? lo | 63 : b < 0xf0 ? lo | 0xfff : std::min(lo | 0x3ffff, kUniMax);
      if (s.hasAll(lo, hi))
        VmReProg::setBit(full, (u8)b);
      else if (s.hasAny(lo, hi))
        VmReProg::setBit(part, (u8)b);
    }
    makeDense();
  }
  bool has(u32 c) const {
    if (c < 0x800)
      return low[c >> 6] >> (c & 63) & 1;
    if (dense.empty())
      return s.has(c);
    const u32 at = c - base;
    return c < base ? below : at >> 6 >= dense.size() ? above : dense[at >> 6] >> (at & 63) & 1;
  }
  void makeDense() {
    const auto first = std::upper_bound(s.r.begin(), s.r.end(), 0x800u, [](u32 v, const auto& e) { return v <= e.second; });
    if (first == s.r.end())
      return;
    below = first->first <= 0x800;
    above = s.r.back().second == kUniMax;
    base = below ? first->second + 1 : first->first;
    const u32 end = above ? s.r.back().first : s.r.back().second + 1;
    if (end <= base || ((end - base) >> 6) + 1 > (size_t)(s.r.end() - first) * 4)
      return;
    dense.assign(((end - base) >> 6) + 1, 0);
    for (auto it = first + below; it != s.r.end(); ++it)
      if (const size_t n = dense.size() * 64, at = it->first - base; at < n)
        setBits(dense.data(), at, std::min<size_t>(it->second - base, n - 1));
  }
  // The bits from `lo` to `hi`
  static void setBits(uint64_t* to, size_t lo, size_t hi) {
    for (size_t w = lo >> 6; w <= hi >> 6; w++)
      to[w] |= (w == lo >> 6 ? ~0ull << (lo & 63) : ~0ull) & (w == hi >> 6 ? ~0ull >> (63 - (hi & 63)) : ~0ull);
  }
  bool ascii() const { return !(full[3] | part[3]); }
  // What `part` leaves open, by all bytes but the last one, if that are few and of one length; otherwise empty
  std::vector<VmReTail> tails() const {
    std::vector<VmReTail> out;
    for (const auto& [lo, hi] : s.r)
      for (u32 c = std::max(lo, 0x80u); c <= hi; c = (c | 63) + 1) {
        char b[utf8::kMostBytes]{};
        const u32 n = (u32)utf8::encode(c, b);
        if (!VmReProg::testBit(part, (u8)b[0]))
          continue;
        u32 key = 0;
        for (u32 i = 0; i + 1 < n; i++)
          key = key << 8 | (u8)b[i];
        // Halves of pairs, and U+FFFD, which stands for bytes that are no character
        const bool odd = c >> 11 == 0xd800 >> 11 || (c <= utf8::kReplacement && utf8::kReplacement <= std::min(hi, c | 63));
        if (out.empty() || out.back().key != key)
          out.push_back({key, n, 0});
        if (odd || out.size() > VmReTail::kMost || n != out[0].bytes)
          return {};
        out.back().last |= ~0ull >> (63 - (std::min(hi, c | 63) - c)) << (c & 63);
      }
    return out;
  }
};

// For compiled expressions: bytes of the character at p if it is in the set, otherwise 0
static int64_t reSetStep(const void* set, const char* p) {
  const u8* q = (const u8*)p;
  return ((const ReCharSet*)set)->has(reTakeChar(q, q + 4)) ? q - (const u8*)p : 0;
}

static constexpr bool reLineEnd(u32 c) { return c == '\n' || c == '\r' || c == 0x2028 || c == 0x2029; }

// The last byte of the next line end, for compiled expressions
static const void* reNextLineEnd(const char* p, const char* end) {
  const char* best = (const char*)memchr(p, '\n', (size_t)(end - p));
  if (const char* c = (const char*)memchr(p, '\r', (size_t)((best ? best : end) - p)))
    best = c;
  for (const char *q = p, *lim = best ? best : end; (q = (const char*)memchr(q, 0xe2, (size_t)(lim - q))); q++)
    if (lim - q > 2 && (u8)q[1] == 0x80 && ((u8)q[2] | 1) == 0xa9)
      return q + 2;
  return best;
}

struct ReNode {
  enum Kind : u8 { Empty,
                   Char,
                   Set,
                   Strs,
                   Seq,
                   Alt,
                   Rep,
                   Group,
                   Backref,
                   Look,
                   Bol,
                   Eol,
                   WordB } kind = Empty;
  bool neg = false, lazy = false, behind = false;
  bool icase = false;  // of a letter of ASCII that has no other forms, of a back reference and of \b
  bool multiline = false;
  u32 cp = 0, minR = 1, maxR = 1;
  u32 idx = 0;             // of the set, the strings or the group
  u32 grpLo = 0, grpHi = 0;  // groups within: from grpLo on, before grpHi
  std::string refName;
  std::vector<u32> refs;
  std::vector<ReNode*> kids;
};

// Strings of a class with /v, by their characters
struct ReTrie {
  struct Node {
    std::vector<std::pair<u32, u32>> next;
    bool end = false;
  };
  std::vector<Node> n{1};
  bool icase = false;

  void add(const std::vector<u32>& s, bool back) {
    u32 at = 0;
    for (size_t i = 0; i < s.size(); i++) {
      const u32 c = s[back ? s.size() - 1 - i : i];
      auto it = std::lower_bound(n[at].next.begin(), n[at].next.end(), std::pair<u32, u32>{c, 0});
      if (it == n[at].next.end() || it->first != c) {
        n[at].next.insert(it, {c, (u32)n.size()});
        at = (u32)n.size();
        n.emplace_back();
      } else
        at = it->second;
    }
    n[at].end = true;
  }
  u32 step(u32 at, u32 c) const {
    const auto& v = n[at].next;
    auto it = std::lower_bound(v.begin(), v.end(), std::pair<u32, u32>{c, 0});
    return it != v.end() && it->first == c ? it->second : 0;
  }
};

struct ReFlags {
  bool icase = false, multiline = false, dotAll = false;
};

// The grammar of ECMA-262 with its Annex B. The pattern is a list of characters as the matcher sees them.
struct ReParser {
  std::vector<u32> pat;
  size_t pos = 0;
  bool uni = false, sets = false, named = false;  // /u or /v, /v, the pattern has named groups
  const bool checks;                              // only for errors and the names of groups: the tree has no sets
  ReFlags fl;
  u32 ngroups = 0, total = 0;
  std::string error;

  std::vector<std::unique_ptr<ReNode>> pool;
  std::vector<std::unique_ptr<ReCharSet>> charSets;
  std::vector<std::unique_ptr<ReTrie>> tries;
  std::map<std::string, std::vector<u32>> groupNames;
  std::vector<std::string> nameOrder;

  explicit ReParser(bool checks) : checks(checks) {}
  using Names = std::set<std::string>;
  struct ClassSet {
    CpSet s;
    std::set<std::vector<u32>> strs;  // everything but single characters
  };

  static constexpr u32 kEnd = ~0u;
  u32 at(size_t off = 0) const { return pos + off < pat.size() ? pat[pos + off] : kEnd; }
  bool eat(u32 c) {
    if (at() != c)
      return false;
    pos++;
    return true;
  }
  bool eat2(char a, char b) {
    if (at() != (u32)(u8)a || at(1) != (u32)(u8)b)
      return false;
    pos += 2;
    return true;
  }
  ReNode* fail(const char* msg) {
    if (error.empty())
      error = msg;
    pos = pat.size();
    return mk(ReNode::Empty);
  }
  ReNode* mk(ReNode::Kind k) {
    pool.push_back(std::make_unique<ReNode>());
    pool.back()->kind = k;
    pool.back()->grpLo = pool.back()->grpHi = ngroups + 1;
    return pool.back().get();
  }
  static bool digit(u32 c) { return c >= '0' && c <= '9'; }
  static bool letter(u32 c) { return c < 128 && ((c | 32) >= 'a' && (c | 32) <= 'z'); }
  static bool isOneOf(u32 c, const char* l) { return c && c < 128 && strchr(l, (int)c); }

  static const CpSet& digits() {
    static const CpSet* s;
    return *shared(s, [] { return CpSet{{'0', '9'}}; });
  }
  static const CpSet& spaces() {
    static const CpSet* s;
    return *shared(s, [] { return CpSet{{9, 13}, {32, 32}, {0xa0, 0xa0}, {0x1680, 0x1680}, {0x2000, 0x200a}, {0x2028, 0x2029}, {0x202f, 0x202f}, {0x205f, 0x205f}, {0x3000, 0x3000}, {0xfeff, 0xfeff}}; });
  }
  static const CpSet& words() {
    static const CpSet* s;
    return *shared(s, [] { return CpSet{{'0', '9'}, {'A', 'Z'}, {'_', '_'}, {'a', 'z'}}; });
  }
  // Made once, by whichever thread comes first
  template <class Fn>
  static const CpSet* shared(const CpSet*& at, Fn make) {
    static std::mutex mu;
    std::lock_guard<std::mutex> lk(mu);
    if (!at)
      at = new CpSet(make());
    return at;
  }

  ReNode* mkSet(CpSet s, bool closeCase) {
    if (checks)
      return mk(ReNode::Set);
    if (closeCase)
      reCloseCase(s, uni);
    ReNode* n = mk(ReNode::Set);
    if (s.single()) {
      n->kind = ReNode::Char;
      n->cp = s.r[0].first;
      return n;
    }
    if (s.r.size() == 2 && s.r[0].first == s.r[0].second && s.r[1].first == s.r[1].second && s.r[0].first < 128 &&
        letter(s.r[0].first) && s.r[1].first == s.r[0].first + 32) {
      n->kind = ReNode::Char;
      n->cp = s.r[1].first;
      n->icase = true;
      return n;
    }
    n->idx = (u32)charSets.size();
    charSets.push_back(std::make_unique<ReCharSet>(std::move(s)));
    return n;
  }
  ReNode* mkChar(u32 c) { return mkSet(CpSet{{c, c}}, fl.icase); }

  // With /v and /i a class consists of folded characters only
  void foldSet(CpSet& s) const {
    if (!sets || !fl.icase)
      return;
    CpSet from, to;
    utf8::each_fold([&](u32 c, u32 folded) {
      if (s.has(c)) {
        from.add(c, c);
        to.add(folded, folded);
      }
    });
    if (from.r.empty())
      return;
    from.norm();
    s = s.without(from);
    s.add(to);
    s.norm();
  }
  CpSet invert(const CpSet& s) const {
    CpSet o = s.inverted();
    if (sets && fl.icase) {
      CpSet all{{0, kUniMax}};
      foldSet(all);
      o = o.common(all);
    }
    return o;
  }
  CpSet wordSet() const {
    CpSet s = words();
    if (uni && fl.icase)
      reCloseCase(s, true);
    return s;
  }
  // \d \D \s \S \w \W, 0 if c is none of them
  bool shortClass(u32 c, CpSet& out) const {
    if (!isOneOf(c, "dDsSwW"))
      return false;
    out = (c | 32) == 'd' ? digits() : (c | 32) == 's' ? spaces() : wordSet();
    foldSet(out);
    if (c < 'a')
      out = invert(out);
    return true;
  }

  std::string utf8(size_t from, size_t to) const {
    std::string o;
    for (size_t i = from; i < to; i++) {
      u32 c = pat[i];
      if (!uni && (c & ~0x3ffu) == 0xd800 && i + 1 < to && (pat[i + 1] & ~0x3ffu) == 0xdc00)
        c = 0x10000 + ((c - 0xd800) << 10) + (pat[++i] - 0xdc00);
      utf8::append(o, c);
    }
    return o;
  }

  bool hex(size_t n, u32& v) const {
    v = 0;
    for (size_t i = 0; i < n; i++) {
      const u32 c = at(i);
      const int h = c < 128 ? vmHexVal((uint8_t)c) : -1;
      if (h < 0)
        return false;
      v = v << 4 | (u32)h;
    }
    return true;
  }
  // What follows \u; code points in braces and pairs of halves only if cp
  bool unicodeEscape(bool cp, u32& v) {
    if (cp && at() == '{') {
      size_t i = pos + 1;
      v = 0;
      for (; i < pat.size() && pat[i] < 128 && vmHexVal((uint8_t)pat[i]) >= 0 && v <= kUniMax; i++)
        v = v << 4 | (u32)vmHexVal((uint8_t)pat[i]);
      if (i == pos + 1 || i >= pat.size() || pat[i] != '}' || v > kUniMax)
        return false;
      pos = i + 1;
      return true;
    }
    if (!hex(4, v))
      return false;
    pos += 4;
    u32 lo = 0;
    if (cp && (v & ~0x3ffu) == 0xd800 && at() == '\\' && at(1) == 'u') {
      pos += 2;
      if (hex(4, lo) && (lo & ~0x3ffu) == 0xdc00) {
        pos += 4;
        v = 0x10000 + ((v - 0xd800) << 10) + (lo - 0xdc00);
      } else
        pos -= 2;
    }
    return true;
  }
  u32 octal() {
    u32 v = 0;
    for (int i = 0; i < 3 && at() >= '0' && at() <= '7' && v * 8 + (at() - '0') <= 255; i++)
      v = v * 8 + (pat[pos++] - '0');
    return v;
  }
  // The character after a backslash, the same in a class and outside
  u32 charEscape(bool inClass) {
    const u32 c = at();
    if (c == kEnd) {
      fail("\\ at end of pattern");
      return 0;
    }
    if (digit(c) && !uni) {
      if (c < '8')
        return octal();
      pos++;
      return c;
    }
    pos++;
    switch (c) {
    case 'f': return '\f';
    case 'n': return '\n';
    case 'r': return '\r';
    case 't': return '\t';
    case 'v': return '\v';
    case '0':
      if (!digit(at()))
        return 0;
      fail(inClass ? "Invalid class escape" : "Invalid decimal escape");
      return 0;
    case 'c':
      if (letter(at()) || (inClass && !uni && (digit(at()) || at() == '_')))
        return pat[pos++] & 31;
      if (uni)
        fail("Invalid unicode escape");
      pos -= !uni;
      return '\\';
    case 'x':
    case 'u': {
      u32 v = 0;
      if (c == 'u' ? unicodeEscape(uni, v) : hex(2, v)) {
        pos += c == 'x' ? 2 : 0;
        return v;
      }
      if (uni)
        fail(c == 'u' ? "Invalid Unicode escape" : "Invalid escape");
      return c;
    }
    }
    if (uni ? !(isOneOf(c, "^$\\.*+?()[]{}|/") || (inClass && c == '-')) : c == 'k' && named)
      fail("Invalid escape");
    return c;
  }
  // \p{...} after the p, with its strings if they are allowed
  bool property(bool neg, ClassSet& out) {
    const size_t from = pos + 1;
    size_t to = from;
    if (at() == '{')
      while (to < pat.size() && pat[to] != '}')
        to++;
    if (at() != '{' || to >= pat.size()) {
      fail("Invalid property name");
      return false;
    }
    const std::string name = utf8(from, to);
    pos = to + 1;
    if (uniProperty(name, out.s)) {
      foldSet(out.s);
      if (neg)
        out.s = invert(out.s);
      return true;
    }
    const bool found = sets && !neg && utf8::each_string(name.data(), name.size(), [&](const u32* c, size_t n) {
      addString(out, std::vector<u32>(c, c + n));
    });
    out.s.norm();
    if (!found)
      fail("Invalid property name");
    return found;
  }

  // --- Classes ---
  void addString(ClassSet& c, std::vector<u32> s) const {
    if (sets && fl.icase)
      for (u32& x : s)
        x = reCanon(x, true);
    if (s.size() == 1)
      c.s.add(s[0], s[0]);
    else
      c.strs.insert(std::move(s));
  }
  // One element of a class without /v; true if it is a single character
  bool classAtom(CpSet& s, u32& c) {
    if (!eat('\\')) {
      c = pat[pos++];
      return true;
    }
    if (shortClass(at(), s)) {
      pos++;
      return false;
    }
    if (uni && (at() == 'p' || at() == 'P')) {
      ClassSet cs;
      pos++;
      property(pat[pos - 1] == 'P', cs);
      s = std::move(cs.s);
      return false;
    }
    if (eat('b'))
      c = '\b';
    else
      c = charEscape(true);
    return true;
  }
  ReNode* parseClass() {
    CpSet s;
    const bool neg = eat('^');
    while (at() != ']') {
      if (at() == kEnd)
        return fail("Unterminated character class");
      CpSet a, b;
      u32 lo = 0, hi = 0;
      const bool one = classAtom(a, lo);
      if (at() == '-' && at(1) != ']' && at(1) != kEnd) {
        pos++;
        const bool other = classAtom(b, hi);
        if (one && other) {
          if (lo > hi)
            return fail("Range out of order in character class");
          s.add(lo, hi);
          continue;
        }
        if (uni)
          return fail("Invalid character class");
        s.add('-', '-');
        s.add(b);
        if (other)
          s.add(hi, hi);
      }
      s.add(a);
      if (one)
        s.add(lo, lo);
    }
    pos++;
    s.norm();
    if (fl.icase)
      reCloseCase(s, uni);
    return mkSet(neg ? s.inverted() : std::move(s), false);
  }

  bool setCharacter(u32& c) {
    if (eat('\\')) {
      if (eat('b'))
        c = '\b';
      else if (isOneOf(at(), "&-!#%,:;<=>@`~"))
        c = pat[pos++];
      else
        c = charEscape(true);
      return error.empty();
    }
    c = at();
    if (c == kEnd || isOneOf(c, "()[]{}/-|") || (c == at(1) && isOneOf(c, "&!#$%*+,.:;<=>?@^`~"))) {
      fail(c == kEnd ? "Unterminated character class" : "Invalid character in character class");
      return false;
    }
    pos++;
    return true;
  }
  // One operand of a class with /v; true if it is a single character
  bool setOperand(ClassSet& out, u32& c) {
    if (eat('[')) {
      out = parseSet();
      return false;
    }
    if (at() == '\\') {
      if (shortClass(at(1), out.s)) {
        pos += 2;
        return false;
      }
      if (at(1) == 'p' || at(1) == 'P') {
        pos += 2;
        property(pat[pos - 1] == 'P', out);
        return false;
      }
      if (at(1) == 'q') {
        pos += 2;
        if (!eat('{')) {
          fail("Invalid escape");
          return false;
        }
        std::vector<u32> cur;
        while (error.empty() && !eat('}')) {
          if (eat('|')) {
            addString(out, std::move(cur));
            cur.clear();
          } else if (setCharacter(c))
            cur.push_back(c);
        }
        addString(out, std::move(cur));
        out.s.norm();
        return false;
      }
    }
    if (setCharacter(c)) {
      out.s.add(c, c);
      foldSet(out.s);
    }
    return true;
  }
  ClassSet parseSet() {
    ClassSet r;
    if (atStackEnd()) {
      fail("Regular expression too large");
      return r;
    }
    const bool neg = eat('^');
    u32 op = 0;  // of the class: 1 union, '&' or '-'
    for (bool first = true; error.empty() && !eat(']'); first = false) {
      if (at() == kEnd) {
        fail("Unterminated character class");
        break;
      }
      const u32 now = at() == '&' && at(1) == '&' ? '&' : at() == '-' && at(1) == '-' ? '-' : 1;
      if (now != 1 || (!first && op != 1)) {
        if (first || now == 1 || (op != now && op != 0)) {
          fail("Invalid set operation in character class");
          break;
        }
        op = now;
        pos += 2;
        if (now == '&' && at() == '&') {
          fail("Invalid character in character class");
          break;
        }
      }
      ClassSet b;
      u32 lo = 0, hi = 0;
      const bool one = setOperand(b, lo);
      if (one && error.empty() && at() == '-' && at(1) != '-') {
        pos++;
        if (op > 1 || !setCharacter(hi) || lo > hi) {
          fail(op > 1 ? "Invalid set operation in character class" : "Range out of order in character class");
          break;
        }
        b.s = CpSet{{lo, hi}};
        foldSet(b.s);
        op = 1;
      }
      if (first)
        r = std::move(b);
      else if (op <= 1) {
        op = 1;
        r.s.add(b.s);
        r.strs.insert(b.strs.begin(), b.strs.end());
      } else {
        r.s.norm();
        r.s = op == '&' ? r.s.common(b.s) : r.s.without(b.s);
        for (auto it = r.strs.begin(); it != r.strs.end();)
          it = (b.strs.count(*it) != 0) == (op == '&') ? std::next(it) : r.strs.erase(it);
      }
      // A second operand without an operator makes it a union
      if (first && error.empty() && at() != ']' && !(at() == '&' && at(1) == '&') && !(at() == '-' && at(1) == '-'))
        op = 1;
    }
    r.s.norm();
    if (neg) {
      if (!r.strs.empty())
        fail("Negated character class may contain strings");
      r.s = invert(r.s);
    }
    return r;
  }
  ReNode* mkClassSet(ClassSet c, bool back) {
    if (c.strs.empty() || checks)
      return mkSet(std::move(c.s), fl.icase);
    if (fl.icase)
      reCloseCase(c.s, true);
    auto t = std::make_unique<ReTrie>();
    t->icase = fl.icase;
    for (const auto& s : c.strs)
      t->add(s, back);
    // The single characters stand between the longer strings and the empty one
    const bool empty = c.strs.count({}) != 0;
    t->n[0].end = false;
    ReNode *a = mk(ReNode::Alt), *q = mk(ReNode::Strs);
    q->idx = (u32)tries.size();
    q->behind = back;
    tries.push_back(std::move(t));
    a->kids = {q};
    if (!c.s.r.empty())
      a->kids.push_back(mkSet(std::move(c.s), false));
    if (empty)
      a->kids.push_back(mk(ReNode::Empty));
    return a;
  }

  // --- Terms ---
  static bool atStackEnd() { return vmStackOverflow(vmCurrentStackPtr(), vmGetStackLimit()); }
  bool behind = false;  // within a look behind

  // Names of groups may be used again in another alternative only
  ReNode* parseAlt(Names& names) {
    if (atStackEnd())
      return fail("Regular expression too large");
    const Names outer = names;
    Names all;
    std::vector<ReNode*> alts;
    ReNode* a = mk(ReNode::Alt);
    do {
      Names mine = outer;
      alts.push_back(parseSeq(mine));
      all.insert(mine.begin(), mine.end());
    } while (eat('|'));
    names = std::move(all);
    a->grpHi = ngroups + 1;
    a->kids = std::move(alts);
    return a->kids.size() == 1 ? a->kids[0] : a;
  }
  ReNode* parseSeq(Names& names) {
    ReNode* seq = mk(ReNode::Seq);
    while (at() != kEnd && at() != '|' && at() != ')') {
      ReNode* n = parseTerm(names);
      seq->kids.push_back(n);
    }
    seq->grpHi = ngroups + 1;
    return seq->kids.size() == 1 ? seq->kids[0] : seq;
  }
  bool quantifier(u32& lo, u32& hi) {
    if (eat('*')) {
      lo = 0;
      hi = UINT32_MAX;
    } else if (eat('+')) {
      lo = 1;
      hi = UINT32_MAX;
    } else if (eat('?')) {
      lo = 0;
      hi = 1;
    } else if (at() == '{') {
      const size_t save = pos++;
      auto num = [&](u32& v) {
        u64 x = 0;
        const size_t b = pos;
        for (; digit(at()); pos++)
          x = std::min<u64>(x * 10 + (at() - '0'), UINT32_MAX);
        v = (u32)x;
        return pos > b;
      };
      bool ok = num(lo);
      hi = lo;
      if (ok && eat(',') && !num(hi))
        hi = UINT32_MAX;
      if (!ok || !eat('}')) {
        pos = save;
        return false;
      }
      if (lo > hi) {
        fail("numbers out of order in {} quantifier");
        return false;
      }
    } else
      return false;
    return true;
  }
  ReNode* parseTerm(Names& names) {
    bool canRepeat = true;
    const u32 g0 = ngroups + 1;
    ReNode* n = parseAtom(names, canRepeat);
    if (!error.empty())
      return n;
    u32 lo = 1, hi = 1;
    if (!canRepeat)
      return n;
    if (!quantifier(lo, hi)) {
      if (uni && at() == '{')
        return fail("Incomplete quantifier");
      return n;
    }
    ReNode* r = mk(ReNode::Rep);
    r->minR = lo;
    r->maxR = hi;
    r->lazy = eat('?');
    r->grpLo = g0;
    r->grpHi = ngroups + 1;
    r->kids = {n};
    return r;
  }
  bool groupName(std::string& name) {
    const size_t from = pos;
    std::string o;
    for (;;) {
      u32 c = at();
      const bool first = o.empty();
      if (c == kEnd)
        break;
      pos++;
      if (c == '>') {
        name = std::move(o);
        return !name.empty();
      }
      if (c == '\\' && !(eat('u') && unicodeEscape(true, c)))
        break;
      if (!uni && (c & ~0x3ffu) == 0xd800 && (at() & ~0x3ffu) == 0xdc00 && at() != kEnd)
        c = 0x10000 + ((c - 0xd800) << 10) + (pat[pos++] - 0xdc00);
      if (!identifier(c, first))
        break;
      utf8::append(o, c);
    }
    pos = from;
    return false;
  }
  static bool identifier(u32 c, bool first) {
    if (c < 128)
      return letter(c) || c == '_' || c == '$' || (!first && digit(c));
    return utf8::has(c, first ? utf8::Property::ID_Start : utf8::Property::ID_Continue) || (!first && (c == 0x200c || c == 0x200d));
  }
  ReNode* parseGroup(Names& names, bool& canRepeat) {
    auto close = [&] {
      if (!eat(')'))
        fail("Unterminated group");
    };
    std::string name;
    if (eat('?')) {
      const bool la = at() == '=' || at() == '!', lb = at() == '<' && (at(1) == '=' || at(1) == '!');
      if (la || lb) {
        pos += lb;
        ReNode* n = mk(ReNode::Look);
        n->neg = pat[pos++] == '!';
        n->behind = lb;
        const bool save = behind;
        behind = lb;
        n->kids = {parseAlt(names)};
        behind = save;
        n->grpHi = ngroups + 1;
        close();
        canRepeat = la && !uni;
        return n;
      }
      if (!eat('<')) {
        ReFlags add, rem;
        bool any = false, minus = false;
        for (;; pos++) {
          const u32 c = at();
          if (c == '-' && !minus) {
            minus = true;
            continue;
          }
          bool ReFlags::*f = c == 'i' ? &ReFlags::icase : c == 'm' ? &ReFlags::multiline : &ReFlags::dotAll;
          if ((c != 'i' && c != 'm' && c != 's') || add.*f || rem.*f)
            break;
          (minus ? rem : add).*f = any = true;
        }
        if (!eat(':') || (minus && !any))
          return fail(any || minus ? "Invalid flag group" : "Invalid group");
        const ReFlags save = fl;
        for (auto f : {&ReFlags::icase, &ReFlags::multiline, &ReFlags::dotAll})
          fl.*f = (fl.*f || add.*f) && !(rem.*f);
        ReNode* n = parseAlt(names);
        fl = save;
        close();
        return n;
      }
      if (!groupName(name))
        return fail("Invalid capture group name");
      if (!names.insert(name).second)
        return fail("Duplicate capture group name");
      auto& l = groupNames[name];
      if (l.empty())
        nameOrder.push_back(name);
      l.push_back(ngroups + 1);
    }
    ReNode* n = mk(ReNode::Group);
    n->idx = ++ngroups;
    n->kids = {parseAlt(names)};
    n->grpHi = ngroups + 1;
    close();
    return n;
  }
  ReNode* parseAtom(Names& names, bool& canRepeat) {
    const u32 c = pat[pos++];
    switch (c) {
    case '^':
    case '$': {
      canRepeat = false;
      ReNode* n = mk(c == '^' ? ReNode::Bol : ReNode::Eol);
      n->multiline = fl.multiline;
      return n;
    }
    case '.': return mkSet(fl.dotAll ? CpSet{{0, kUniMax}} : CpSet{{'\n', '\n'}, {'\r', '\r'}, {0x2028, 0x2029}}.inverted(), false);
    case '(': return parseGroup(names, canRepeat);
    case '[': return sets ? mkClassSet(parseSet(), behind) : parseClass();
    case '*':
    case '+':
    case '?': return fail("Nothing to repeat");
    case '{':
      if (uni)
        return fail("Nothing to repeat");
      pos--;
      if (u32 lo, hi; quantifier(lo, hi))
        return fail("Nothing to repeat");
      if (error.empty())
        pos++;
      break;
    case '}':
    case ']':
      if (uni)
        return fail("Lone quantifier brackets");
      break;
    case '\\': return parseEscape(canRepeat);
    }
    return mkChar(c);
  }
  ReNode* parseEscape(bool& canRepeat) {
    const u32 c = at();
    if (c == 'b' || c == 'B') {
      pos++;
      canRepeat = false;
      ReNode* n = mk(ReNode::WordB);
      n->neg = c == 'B';
      n->icase = uni && fl.icase;
      return n;
    }
    CpSet s;
    if (shortClass(c, s)) {
      pos++;
      return mkSet(std::move(s), fl.icase);
    }
    if (uni && (c == 'p' || c == 'P')) {
      ClassSet cs;
      pos++;
      property(c == 'P', cs);
      return mkClassSet(std::move(cs), behind);
    }
    if (c >= '1' && c <= '9') {
      const size_t save = pos;
      u64 v = 0;
      for (; digit(at()); pos++)
        v = std::min<u64>(v * 10 + (at() - '0'), UINT32_MAX);
      if (v <= total) {
        ReNode* n = mk(ReNode::Backref);
        n->refs = {(u32)v};
        n->icase = fl.icase;
        return n;
      }
      if (uni)
        return fail("Invalid escape");
      pos = save;
    }
    if (c == 'k' && (uni || named)) {
      ReNode* n = mk(ReNode::Backref);
      pos++;
      if (!eat('<') || !groupName(n->refName))
        return fail("Invalid named reference");
      n->icase = fl.icase;
      return n;
    }
    return mkChar(charEscape(false));
  }

  ReNode* parse(std::string_view src, ReFlags f, bool u, bool v) {
    uni = u || v;
    sets = v;
    fl = f;
    pat.reserve(src.size());
    const u8 *p = (const u8*)src.data(), *end = p + src.size();
    while (p < end) {
      const u32 c = reTakeChar(p, end);
      if (c > 0xffff && !uni) {
        pat.push_back(0xd800 + ((c - 0x10000) >> 10));
        pat.push_back(0xdc00 + (c & 0x3ff));
      } else
        pat.push_back(c);
    }
    // How many groups there are decides what \1 and \k mean
    bool cls = false;
    for (size_t i = 0; i < pat.size(); i++) {
      if (pat[i] == '\\')
        i++;
      else if (pat[i] == '[')
        cls = true;
      else if (pat[i] == ']')
        cls = false;
      else if (pat[i] == '(' && !cls) {
        pos = i + 1;
        const bool name = at() == '?' && at(1) == '<' && at(2) != '=' && at(2) != '!';
        total += at() != '?' || name;
        named |= name;
      }
    }
    pos = 0;
    Names names;
    ReNode* root = parseAlt(names);
    if (error.empty() && at() == ')')
      fail("Unmatched ')'");
    for (auto& n : pool)
      if (n->kind == ReNode::Backref && !n->refName.empty()) {
        auto it = groupNames.find(n->refName);
        if (it == groupNames.end())
          fail("Invalid named capture referenced");
        else
          n->refs = it->second;
      }
    pat = {};
    return root;
  }
};

// Called now and then by a long match, and with full = true when the stack has reached its limit; may leave by longjmp()
struct ReEngine;
struct ReHost {
  void* ctx = nullptr;
  void (*tick)(void* ctx, bool full) = nullptr;
  // Has another thread call ReEngine::makeCode(wide); false if there is none
  bool (*compile)(void* ctx, std::shared_ptr<const ReEngine> eng, bool wide) = nullptr;
};

// The program for the matcher in this file
struct ReInsn {
  enum Op : u8 {
    Char,
    Set,
    Strs,
    Backref,  // a: index into refs
    Bol,
    Eol,
    WordB,
    Save,      // a: register
    Clear,     // registers from a on, before b: they have no value
    Zero,      // a: register
    Jump,      // a: target
    Split,     // a: target to try later
    RepSet,    // the set or character of the next instruction, min to max times
    Loop,      // a: counter, b: exit, min to max times
    LoopNext,  // a: counter, b: the Loop, max: 1 if the body can be empty
    Look,      // a: where it goes on
    LookEnd,
    Match,
  } op = Match;
  bool back = false, neg = false, lazy = false, icase = false, multiline = false;
  u32 a = 0, b = 0, min = 0, max = 0;
};

struct ReEngine : std::enable_shared_from_this<ReEngine> {
  u32 ngroups = 0;
  bool uni = false, anchoredBol = false, isPureLit = false;
  std::string prefix;  // bytes every match begins with
  std::string error;
  std::map<std::string, std::vector<u32>> groupNameMap;
  std::vector<std::string> uniqueGroupNames;

  static constexpr u32 kInlineGrps = 32;
  u32 looks = 0;                            // lookarounds inside each other, each one a call of the matcher
  static constexpr size_t kLookStack = 512;  // of the stack for such a call
  // Off for --interp, so that a test can compare the two
  inline static bool useJit = true;

  size_t memSize() const { return sizeof(*this) + code.size() * sizeof(ReInsn) + tree.size() * (sizeof(ReNode) + 32) + charSets.size() * sizeof(ReCharSet); }

  // Finds the errors and the groups. Everything else waits for the first search, which many expressions never see
  void compile(std::string_view pat, ReFlags f, bool u, bool v) {
    ReParser p(true);
    p.parse(pat, f, u, v);
    error = std::move(p.error);
    if (!error.empty())
      return;
    uni = u || v;
    ngroups = p.ngroups;
    groupNameMap = std::move(p.groupNames);
    uniqueGroupNames = std::move(p.nameOrder);
    source = pat;
    flags = f;
    sets = v;
  }
  bool isBuilt() const { return built; }
  void build() {
    ReParser p(false);
    const ReNode* root = p.parse(source, flags, uni && !sets, sets);
    source = {};
    built = true;
    charSets = std::move(p.charSets);
    tries = std::move(p.tries);
    nregs = (ngroups + 1) * 2;
    emit(root, false);
    put(ReInsn::Match);
    analyze(root);
    tree = std::move(p.pool);
    top = root;
  }

  // Finds a match from `from` on, or only there if sticky; the places of the groups go to grps. ascii: the text is
  // ASCII only. compiled: false for a text that is not proper WTF-8.
  bool search(std::string_view s, size_t from, bool sticky, bool ascii, bool compiled, int32_t* grps, const ReHost& host,
              bool verifyIr = false) const {
    if (!error.empty())
      return false;
    if (__builtin_expect(!built, 0))
      const_cast<ReEngine*>(this)->build();
    if (from > s.size() || (anchoredBol && from > 0))
      return false;
    const Code& prog = jit[!ascii];
    if (compiled && useJit) {
      VmReJitFn fn = codeIfAny(!ascii);
      if (!fn && !prog.jitTried && (verifyIr || s.size() - from >= kLongText || prog.work >= kHereWork)) {
        prog.jitTried = true;
        fn = makeCode(!ascii, verifyIr);
      }
      if (fn) {
        if (const int64_t r = fn(s.data(), s.size(), from, sticky ? 1 : 0, grps); r >= -1)
          return r >= 0;
      } else if (prog.work >= kThreadWork && !prog.jitTried && host.compile) {
        if (auto self = weak_from_this().lock())
          prog.jitTried = host.compile(host.ctx, std::move(self), !ascii);
      }
    }
    Run r{*this, (const u8*)s.data(), (const u8*)s.data() + s.size(), host};
    static thread_local std::vector<int32_t> regs;
    if (regs.size() < nregs)
      regs.resize(nregs);
    r.regs = regs.data();
    const size_t limit = sticky || anchoredBol ? from : s.size();
    struct Count {
      const Code& prog;
      const Run& r;
      size_t from, to;
      ~Count() { prog.work += 16 + r.steps + (to - from); }
    } count{prog, r, from, from};
    for (size_t i = from; i <= limit;) {
      count.to = i;
      if (!sticky && !anchoredBol) {
        if (!prefix.empty()) {
          i = vmFind(s, prefix, i);
          if (i == s.npos)
            return false;
        } else if (hasFirst) {
          while (i < s.size() && !VmReProg::testBit(first, (u8)s[i]))
            i++;
          if (i == s.size())
            return false;
        }
      }
      std::fill_n(r.regs, nregs, -1);
      int32_t end = 0;
      if (r.run(0, (int32_t)i, end)) {
        count.to = std::max(i, (size_t)end);
        grps[0] = (int32_t)i;
        grps[1] = end;
        for (u32 g = 1; g <= ngroups; g++) {
          const bool set = r.regs[g * 2] >= 0 && r.regs[g * 2 + 1] >= 0;
          grps[g * 2] = set ? r.regs[g * 2] : -1;
          grps[g * 2 + 1] = set ? r.regs[g * 2 + 1] : -1;
        }
        return true;
      }
      if (i >= limit)
        break;
      i += reCharLen((const u8*)s.data() + i, r.end);
    }
    return false;
  }

  // The machine code if there is any yet. It gives the end of the match, -1 for none and -2 if it gave up
  VmReJitFn codeIfAny(bool wide) const { return __atomic_load_n(&jit[wide].jitFn, __ATOMIC_ACQUIRE); }
  // The machine code for a text that is ASCII only or `wide`. Any thread may make it
  VmReJitFn makeCode(bool wide, bool verifyIr = false) const {
    VmReProg p;
    buildJit(p, top, wide);
    const VmReJitFn fn = vmReCompileJit(p, verifyIr);
    if (fn)
      __atomic_store_n(&jit[wide].jitFn, fn, __ATOMIC_RELEASE);
    return fn;
  }

private:
  // A compilation takes about as long as 50,000 steps. On another thread it costs the script nothing
  static constexpr u64 kThreadWork = 2048, kHereWork = 65536;
  static constexpr size_t kLongText = 65536;
  u32 openLooks = 0;
  std::string source;  // until it is built
  ReFlags flags;
  bool sets = false, built = false;
  std::vector<ReInsn> code;
  std::vector<std::vector<u32>> refs;
  std::vector<std::unique_ptr<ReCharSet>> charSets;
  std::vector<std::unique_ptr<ReTrie>> tries;
  u32 nregs = 0;
  bool hasFirst = false;
  uint64_t first[4] = {0, 0, 0, 0};
  std::vector<std::unique_ptr<ReNode>> tree;
  const ReNode* top = nullptr;
  struct Code {
    mutable VmReJitFn jitFn = nullptr;
    mutable bool jitTried = false;
    mutable u64 work = 0;  // of the matcher that interprets
  };
  Code jit[2];  // for ASCII, for everything else

  // --- Program of the matcher ---
  size_t put(ReInsn::Op op, u32 a = 0, u32 b = 0) {
    code.emplace_back();
    code.back().op = op;
    code.back().a = a;
    code.back().b = b;
    return code.size() - 1;
  }
  static bool canBeEmpty(const ReNode* n) {
    switch (n->kind) {
    case ReNode::Char:
    case ReNode::Set:
    case ReNode::Strs: return false;
    case ReNode::Seq: return std::all_of(n->kids.begin(), n->kids.end(), canBeEmpty);
    case ReNode::Alt: return std::any_of(n->kids.begin(), n->kids.end(), canBeEmpty);
    case ReNode::Rep: return !n->minR || canBeEmpty(n->kids[0]);
    case ReNode::Group: return canBeEmpty(n->kids[0]);
    default: return true;
    }
  }
  void emit(const ReNode* n, bool back) {
    switch (n->kind) {
    case ReNode::Empty: break;
    case ReNode::Char:
    case ReNode::Set: {
      const size_t i = put(n->kind == ReNode::Char ? ReInsn::Char : ReInsn::Set, n->kind == ReNode::Char ? n->cp : n->idx);
      code[i].back = back;
      code[i].icase = n->icase;
      break;
    }
    case ReNode::Strs: code[put(ReInsn::Strs, n->idx)].back = back; break;
    case ReNode::Seq:
      for (size_t i = 0; i < n->kids.size(); i++)
        emit(n->kids[back ? n->kids.size() - 1 - i : i], back);
      break;
    case ReNode::Alt: {
      std::vector<size_t> out;
      for (size_t i = 0; i < n->kids.size(); i++) {
        const bool more = i + 1 < n->kids.size();
        const size_t sp = more ? put(ReInsn::Split) : 0;
        emit(n->kids[i], back);
        if (more) {
          out.push_back(put(ReInsn::Jump));
          code[sp].a = (u32)code.size();
        }
      }
      for (size_t j : out)
        code[j].a = (u32)code.size();
      break;
    }
    case ReNode::Rep: emitRep(n, back); break;
    case ReNode::Group:
      put(ReInsn::Save, n->idx * 2 + back);
      emit(n->kids[0], back);
      put(ReInsn::Save, n->idx * 2 + !back);
      break;
    case ReNode::Backref: {
      const size_t i = put(ReInsn::Backref, (u32)refs.size());
      refs.push_back(n->refs);
      code[i].back = back;
      code[i].icase = n->icase;
      break;
    }
    case ReNode::Look: {
      const size_t i = put(ReInsn::Look);
      code[i].neg = n->neg;
      looks = std::max(looks, ++openLooks);
      emit(n->kids[0], n->behind);
      openLooks--;
      put(ReInsn::LookEnd);
      code[i].a = (u32)code.size();
      break;
    }
    case ReNode::Bol:
    case ReNode::Eol:
      code[put(n->kind == ReNode::Bol ? ReInsn::Bol : ReInsn::Eol)].multiline = n->multiline;
      break;
    case ReNode::WordB: {
      const size_t i = put(ReInsn::WordB);
      code[i].neg = n->neg;
      code[i].icase = n->icase;
      break;
    }
    }
  }
  void emitRep(const ReNode* n, bool back) {
    const ReNode* k = n->kids[0];
    if (!n->maxR)
      return;
    if (n->minR == 1 && n->maxR == 1)
      return emit(k, back);
    if (k->kind == ReNode::Char || k->kind == ReNode::Set) {
      const size_t i = put(ReInsn::RepSet);
      code[i].min = n->minR;
      code[i].max = n->maxR;
      code[i].lazy = n->lazy;
      code[i].back = back;
      emit(k, back);
      return;
    }
    const u32 cnt = nregs;
    nregs += 2;  // the counter and where the turn began
    put(ReInsn::Zero, cnt);
    const size_t l = put(ReInsn::Loop, cnt);
    code[l].min = n->minR;
    code[l].max = n->maxR;
    code[l].lazy = n->lazy;
    put(ReInsn::Save, cnt + 1);
    if (n->grpHi > n->grpLo)
      put(ReInsn::Clear, n->grpLo * 2, n->grpHi * 2);
    emit(k, back);
    const size_t e = put(ReInsn::LoopNext, cnt, (u32)l);
    code[e].min = n->minR;
    code[e].max = canBeEmpty(k);
    code[l].b = (u32)code.size();
  }

  // --- What a match begins with, in bytes ---
  static void addUtf8(u32 c, std::string& o) { utf8::append(o, c); }
  // Appends to the prefix; false if it ends within n. pure: nothing but the prefix is matched
  bool findPrefix(const ReNode* n, bool& pure) {
    switch (n->kind) {
    case ReNode::Empty: return true;
    case ReNode::Char:
      if (n->icase)
        break;
      addUtf8(n->cp, prefix);
      return true;
    case ReNode::Seq:
      for (const ReNode* k : n->kids)
        if (!findPrefix(k, pure))
          return false;
      return true;
    case ReNode::Group: pure = false; return findPrefix(n->kids[0], pure);
    case ReNode::Bol:
    case ReNode::WordB: pure = false; return true;
    case ReNode::Look: pure = false; return n->behind;
    case ReNode::Rep: {
      const ReNode* k = n->kids[0];
      if (k->kind != ReNode::Char || k->icase)
        break;
      const u32 times = std::min(n->minR, 32u);
      for (u32 i = 0; i < times; i++)
        addUtf8(k->cp, prefix);
      if (n->maxR == times)
        return true;
      break;
    }
    default: break;
    }
    pure = false;
    return false;
  }
  // Adds the bytes n can begin with; false if n can match nothing and what follows counts too
  bool findFirst(const ReNode* n, bool& known) {
    switch (n->kind) {
    case ReNode::Char: {
      std::string c;
      addUtf8(n->cp, c);
      VmReProg::setBit(first, (u8)c[0]);
      if (n->icase)
        VmReProg::setBit(first, (u8)(c[0] ^ 32));
      return true;
    }
    case ReNode::Set:
      for (int w = 0; w < 4; w++)
        first[w] |= charSets[n->idx]->full[w] | charSets[n->idx]->part[w];
      return true;
    case ReNode::Seq:
      return std::any_of(n->kids.begin(), n->kids.end(), [&](const ReNode* k) { return findFirst(k, known); });
    case ReNode::Alt: {
      bool all = true;
      for (const ReNode* k : n->kids)
        all &= findFirst(k, known);
      return all;
    }
    case ReNode::Rep: return n->maxR && findFirst(n->kids[0], known) && n->minR;
    case ReNode::Group: return findFirst(n->kids[0], known);
    case ReNode::Strs:
      for (const auto& [c, to] : tries[n->idx]->n[0].next) {
        CpSet s{{c, c}};
        if (tries[n->idx]->icase)
          reCloseCase(s, true);
        for (const auto& e : s.r) {
          std::string b;
          addUtf8(e.first, b);
          VmReProg::setBit(first, (u8)b[0]);
        }
      }
      return true;
    case ReNode::Backref: known = false; return false;
    default: return false;
    }
  }
  static bool startsAtBol(const ReNode* n) {
    switch (n->kind) {
    case ReNode::Bol: return !n->multiline;
    case ReNode::Seq: return !n->kids.empty() && startsAtBol(n->kids[0]);
    case ReNode::Group: return startsAtBol(n->kids[0]);
    case ReNode::Look: return !n->neg && !n->behind && startsAtBol(n->kids[0]);
    case ReNode::Alt: return std::all_of(n->kids.begin(), n->kids.end(), startsAtBol);
    default: return false;
    }
  }
  void analyze(const ReNode* root) {
    bool pure = true, known = true;
    findPrefix(root, pure);
    isPureLit = pure && !prefix.empty();
    anchoredBol = startsAtBol(root);
    hasFirst = findFirst(root, known) && known;
  }

  // --- Input for the compiler ---
  // Bytes of a character as nodes of their own
  static u32 lowerBytes(VmReProg& p, u32 c, bool icase, bool back) {
    std::string b;
    addUtf8(c, b);
    const u32 id = p.addNode(b.size() == 1 ? VmReNode::Lit : VmReNode::Seq);
    if (back)
      std::reverse(b.begin(), b.end());
    for (size_t i = 0; i < b.size(); i++) {
      const u32 k = b.size() == 1 ? id : p.addNode(VmReNode::Lit);
      p.nodes[k].ch = (u8)b[i];
      p.nodes[k].back = back;
      p.nodes[k].icase = icase;
      if (k != id)
        p.nodes[id].kids.push_back(k);
    }
    return id;
  }
  // The end of a back reference that ignores case, as the matcher finds it
  template<bool uni, bool back>
  static int64_t refStep(const char* text, intptr_t b, intptr_t z, intptr_t at, intptr_t len) {
    return Run::sameFolded((const u8*)text, (const u8*)text + len, uni, back, b, z, at);
  }
  u32 lower(VmReProg& p, const ReNode* n, bool wide, bool back, u32 depth) const {
    const u32 id = lowerNode(p, n, wide, back, depth);
    if (p.supported)
      p.nodes[id].back = back;
    return id;
  }
  u32 lowerNode(VmReProg& p, const ReNode* n, bool wide, bool back, u32 depth) const {
    if (!p.supported || depth > 128 || p.nodes.size() >= VmReProg::kMaxNodes) {
      p.supported = false;
      return 0;
    }
    auto withKids = [&](VmReNode::Kind k) {
      const u32 id = p.addNode(k);
      std::vector<u32> ks;
      for (const ReNode* c : n->kids)
        ks.push_back(lower(p, c, wide, k == VmReNode::Look ? n->behind : back, depth + 1));
      if (back && k == VmReNode::Seq)
        std::reverse(ks.begin(), ks.end());
      p.nodes[id].kids = std::move(ks);
      return id;
    };
    switch (n->kind) {
    case ReNode::Empty: return p.addNode(VmReNode::Empty);
    case ReNode::Char:
      return n->cp < 128 || wide ? lowerBytes(p, n->cp, n->icase, back) : p.addNode(VmReNode::ClassMask);  // of nothing
    case ReNode::Set: {
      const ReCharSet& s = *charSets[n->idx];
      const u32 id = p.addNode(VmReNode::ClassMask);
      std::memcpy(p.nodes[id].mask, s.full, wide ? 32 : 16);
      if (wide && !s.ascii()) {
        p.nodes[id].wide = true;
        p.nodes[id].set = &s;
        std::memcpy(p.nodes[id].part, s.part, 32);
        p.nodes[id].tails = s.tails();
      }
      return id;
    }
    case ReNode::Seq: return withKids(VmReNode::Seq);
    case ReNode::Alt: return withKids(VmReNode::Alt);
    case ReNode::Rep: {
      if (!n->maxR)
        return p.addNode(VmReNode::Empty);
      const u32 id = withKids(VmReNode::Rep);
      p.nodes[id].minR = n->minR;
      p.nodes[id].maxR = n->maxR;
      p.nodes[id].lazy = n->lazy;
      return id;
    }
    case ReNode::Group: {
      const u32 id = withKids(VmReNode::Group);
      p.nodes[id].grpIdx = n->idx;
      return id;
    }
    case ReNode::Look: {
      const u32 id = withKids(VmReNode::Look);
      p.nodes[id].neg = n->neg;
      return id;
    }
    case ReNode::Backref: {
      const u32 id = p.addNode(VmReNode::Backref);
      p.nodes[id].refs = n->refs;
      if (n->icase)
        p.nodes[id].refStep = back ? uni ? refStep<true, true> : refStep<false, true> : uni ? refStep<true, false> : refStep<false, false>;
      return id;
    }
    case ReNode::Bol:
    case ReNode::Eol: {
      const u32 id = p.addNode(n->kind == ReNode::Bol ? VmReNode::Bol : VmReNode::Eol);
      p.nodes[id].multiline = n->multiline;
      return id;
    }
    case ReNode::WordB: {
      if (wide && n->icase)
        break;
      const u32 id = p.addNode(VmReNode::WordB);
      p.nodes[id].neg = n->neg;
      return id;
    }
    default: break;
    }
    p.supported = false;
    return 0;
  }
  void buildJit(VmReProg& p, const ReNode* root, bool wide) const {
    p.ngroups = ngroups;
    p.wide = wide;
    p.jsLines = true;
    p.setStep = reSetStep;
    p.nextLineEnd = reNextLineEnd;
    p.supported = ngroups <= VmReProg::kMaxGroups;
    if (p.supported)
      p.root = lower(p, root, wide, false, 0);
    p.prepare();
  }

  // --- The matcher: a stack of what to try next and of registers to restore ---
  struct Entry {
    u32 what;  // kind in the lowest two bits, instruction or register above
    int32_t a, b;
  };
  enum Kind : u32 { Choice,
                    Restore,
                    Greedy,
                    Lazy };

  struct Run {
    const ReEngine& e;
    const u8 *base, *end;
    const ReHost& host;
    int32_t* regs = nullptr;
    size_t top = 0;
    u32 steps = 0;

    static constexpr size_t kMaxStack = (size_t)1 << 25;
    static std::vector<Entry>& stack() {
      static thread_local std::vector<Entry> s;
      return s;
    }
    void push(u32 what, Kind k, int32_t a, int32_t b) {
      auto& s = stack();
      if (__builtin_expect(top == s.size(), 0)) {
        if (top >= kMaxStack && host.tick)
          host.tick(host.ctx, true);
        s.resize(std::max<size_t>(1024, top * 2));
      }
      s[top++] = {what << 2 | k, a, b};
    }
    void setReg(u32 r, int32_t v) {
      if (regs[r] != v) {
        push(r, Restore, regs[r], 0);
        regs[r] = v;
      }
    }
    const u8* prevChar(const u8* p) const { return prevChar(base, p); }
    static const u8* prevChar(const u8* base, const u8* p) { return base + utf8::last_start((const char*)base, (size_t)(p - base)); }
    bool next(const u8*& p, bool back, u32& c) const { return next(base, end, p, back, c); }
    // One character from p on, or before p; false if there is none
    static bool next(const u8* base, const u8* end, const u8*& p, bool back, u32& c) {
      if (p == (back ? base : end))
        return false;
      if (back)
        p = prevChar(base, p);
      const u8* q = p;
      c = reTakeChar(back ? q : p, end);
      return true;
    }
    bool matches(const ReInsn& i, u32 c) const {
      if (i.op == ReInsn::Char)
        return i.icase ? c < 128 && (c | 32) == i.a : c == i.a;
      return e.charSets[i.a]->has(c);
    }
    bool one(const ReInsn& i, const u8*& p) const {
      const u8* q = p;
      u32 c = 0;
      if (!next(q, i.back, c) || !matches(i, c))
        return false;
      p = q;
      return true;
    }
    bool wordAt(const u8* p, bool back, bool uniCase) const {
      u32 c = 0;
      return next(p, back, c) && (ReParser::letter(c) || ReParser::digit(c) || c == '_' || (uniCase && (c == 0x17f || c == 0x212a)));
    }
    bool backref(const ReInsn& i, const u8*& p) const {
      int32_t b = -1, z = -1;
      for (u32 g : e.refs[i.a])
        if (regs[g * 2] >= 0 && regs[g * 2 + 1] >= 0) {
          b = regs[g * 2];
          z = regs[g * 2 + 1];
        }
      if (z <= b)
        return true;
      const size_t n = (size_t)(z - b);
      if (!i.icase) {
        if ((size_t)(i.back ? p - base : end - p) < n || memcmp(base + b, i.back ? p - n : p, n) != 0)
          return false;
        p += i.back ? -(ptrdiff_t)n : (ptrdiff_t)n;
        return true;
      }
      const ptrdiff_t to = sameFolded(base, end, e.uni, i.back, b, z, p - base);
      if (to < 0)
        return false;
      p = base + to;
      return true;
    }
    // Where the characters of [b, z) end, or begin if `back`, at `at` of the text if case is ignored; -1: they do not
    static ptrdiff_t sameFolded(const u8* base, const u8* end, bool uni, bool back, ptrdiff_t b, ptrdiff_t z, ptrdiff_t at) {
      const u8 *q = base + (back ? z : b), *stop = base + (back ? b : z), *t = base + at;
      while (q != stop) {
        u32 c = 0, d = 0;
        next(base, end, q, back, c);
        if (!next(base, end, t, back, d) || (c != d && reCanon(c, uni) != reCanon(d, uni)))
          return -1;
      }
      return t - base;
    }

    bool run(u32 pc, int32_t at, int32_t& out) {
      const size_t bottom = top;
      const ReInsn* code = e.code.data();
      const u8* p = base + at;
      auto here = [&] { return (int32_t)(p - base); };
      for (;;) {
        const ReInsn& i = code[pc];
        bool ok = true;
        pc++;
        switch (i.op) {
        case ReInsn::Char:
        case ReInsn::Set: ok = one(i, p); break;
        case ReInsn::Strs: {
          const ReTrie& t = *e.tries[i.a];
          const u8 *q = p, *best = nullptr;
          u32 c = 0;
          for (u32 n = 0; next(q, i.back, c) && (n = t.step(n, t.icase ? reCanon(c, true) : c));)
            if (t.n[n].end) {
              if (best)
                push(pc, Choice, (int32_t)(best - base), 0);
              best = q;
            }
          ok = best != nullptr;
          p = ok ? best : p;
          break;
        }
        case ReInsn::Backref: ok = backref(i, p); break;
        case ReInsn::Bol: {
          const u8* q = p;
          u32 c = 0;
          ok = p == base || (i.multiline && next(q, true, c) && reLineEnd(c));
          break;
        }
        case ReInsn::Eol: {
          const u8* q = p;
          u32 c = 0;
          ok = p == end || (i.multiline && next(q, false, c) && reLineEnd(c));
          break;
        }
        case ReInsn::WordB: ok = (wordAt(p, true, i.icase) != wordAt(p, false, i.icase)) != i.neg; break;
        case ReInsn::Save: setReg(i.a, here()); break;
        case ReInsn::Clear:
          for (u32 r = i.a; r < i.b; r++)
            setReg(r, -1);
          break;
        case ReInsn::Zero: setReg(i.a, 0); break;
        case ReInsn::Jump: pc = i.a; break;
        case ReInsn::Split: push(i.a, Choice, here(), 0); break;
        case ReInsn::RepSet: {
          const ReInsn& c = code[pc++];
          u32 n = 0;
          while (n < i.min && one(c, p))
            n++;
          if (n < i.min) {
            ok = false;
            break;
          }
          if (i.lazy) {
            if (n < i.max)
              push(pc, Lazy, here(), (int32_t)std::min(i.max == UINT32_MAX ? (u32)INT32_MAX : i.max - n, (u32)INT32_MAX));
            break;
          }
          const int32_t least = here();
          while ((n < i.max || i.max == UINT32_MAX) && one(c, p))
            n++;
          if (here() != least)
            push(pc, Greedy, here(), least);
          break;
        }
        case ReInsn::Loop: {
          const u32 n = (u32)regs[i.a];
          if (n >= i.min) {
            if (n >= i.max && i.max != UINT32_MAX) {
              pc = i.b;
              break;
            }
            push(i.lazy ? pc : i.b, Choice, here(), 0);
            if (i.lazy) {
              pc = i.b;
              break;
            }
          }
          break;
        }
        case ReInsn::LoopNext: {
          const u32 n = std::min((u32)regs[i.a] + 1, (u32)INT32_MAX);
          if (i.max && n > i.min && here() == regs[i.a + 1]) {
            ok = false;
            break;
          }
          setReg(i.a, (int32_t)n);
          pc = i.b;
          break;
        }
        case ReInsn::Look: {
          int32_t q = 0;
          const size_t low = top;
          const bool hit = run(pc, here(), q);
          auto& s = stack();
          if (hit && i.neg)
            for (; top > low; top--)
              undo(s[top - 1]);
          if (hit && !i.neg) {
            size_t n = low;
            for (size_t k = low; k < top; k++)
              if ((s[k].what & 3) == Restore)
                s[n++] = s[k];
            top = n;
          }
          ok = hit != i.neg;
          pc = i.a;
          break;
        }
        case ReInsn::LookEnd:
        case ReInsn::Match: out = here(); return true;
        }
        if (ok)
          continue;
        // Back to the last choice
        for (;;) {
          if (top == bottom)
            return false;
          if (!(++steps & 0xffff) && host.tick)
            host.tick(host.ctx, false);
          Entry& t = stack()[top - 1];
          const u32 what = t.what >> 2;
          if ((t.what & 3) == Restore) {
            undo(t);
            top--;
            continue;
          }
          pc = what;
          p = base + t.a;
          if ((t.what & 3) == Choice) {
            top--;
            break;
          }
          const ReInsn& c = code[pc - 1];
          if ((t.what & 3) == Lazy) {
            if (!one(c, p)) {
              top--;
              continue;
            }
            t.a = here();
            if (t.b != INT32_MAX && !--t.b)
              top--;
            break;
          }
          // One character less, or as many as it takes for a byte that has to follow
          const ReInsn& f = code[pc];
          const bool want = f.op == ReInsn::Char && !f.icase && !f.back && !c.back && f.a < 128;
          do
            p = c.back ? p + reCharLen(p, end) : prevChar(p);
          while (want && here() != t.b && *p != f.a);
          t.a = here();
          if (t.a == t.b)
            top--;
          break;
        }
      }
    }
    void undo(const Entry& t) {
      if ((t.what & 3) == Restore)
        regs[t.what >> 2] = t.a;
    }
  };
};
