// rivr - shared RIR-compiled native regex JIT for VMs and core libraries
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include "vm_find.h"
#include "vm_jit.h"
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

// Compiled native regex entrypoint:
//   mode: 0 = search from `from`, 1 = sticky/lookingAt at `from`, 2 = fullMatch [from, len]
//   returns >= 0 (match end offset, grps[0..2*ngroups+1] filled), -1 (no match), -2 (fallback)
using VmReJitFn = int64_t (*)(const char* s, size_t len, size_t from, int64_t mode, int32_t* grps);

// Characters whose bytes are all the same but for the last one
struct VmReTail {
  static constexpr size_t kMost = 4;  // that are worth code in line
  u32 key;                            // the bytes before it, the first one in the highest place
  u32 bytes;                          // in all
  uint64_t last;                      // what the lowest 6 bits of the last one can be
};
struct VmReNode {
  enum Kind : u8 {
    Empty,
    Lit,
    LitStr,
    Dot,
    ClassMask,
    Bol,
    Eol,
    WordB,
    Seq,
    Alt,
    Rep,
    Group,
    Look,  // ahead, or behind where its contents have `back`
    Backref,
  } kind = Empty;
  bool neg = false;
  bool lazy = false;
  bool icase = false;
  bool multiline = false;
  bool dotAll = false;
  bool hasGroup = false;
  bool canMatchEmpty = false;
  bool isSingleByte = false;
  bool back = false;  // is matched from its end, in a look behind; a Seq has its parts in that order
  bool wide = false;  // of a character that can have more than one byte: `mask` decides by the first one, `part` not
  u8 ch = 0;
  u32 minR = 1, maxR = 1;
  u32 grpIdx = 0;
  u32 strOff = 0, strLen = 0;
  size_t minBytes = 0, maxBytes = 0;
  uint64_t groupMask = 0;
  uint64_t refMask = 0;   // groups that are referred to within
  uint64_t mask[4] = {0, 0, 0, 0};
  uint64_t part[4] = {0, 0, 0, 0};
  const void* set = nullptr;  // for VmReProg::setStep where `part` holds
  std::vector<VmReTail> tails;  // the same for compiled code, if there are any
  std::vector<u32> kids;
  std::vector<u32> refs;  // groups of a Backref, of which at most one has matched
  // For a Backref that ignores case: where text[b, z) ends, or begins if `back`, at `at`; -1 if it is not there
  int64_t (*refStep)(const char* text, intptr_t b, intptr_t z, intptr_t at, intptr_t len) = nullptr;
};

struct VmReProg {
  static constexpr u32 kMaxNodes = 512;
  static constexpr u32 kMaxGroups = 31;
  static constexpr u32 kJitThreshold = 4;

  std::vector<VmReNode> nodes;
  std::string litPool;
  u32 root = 0;
  u32 ngroups = 0;
  bool multiline = false, dotAll = false, icase = false;
  bool allowFullMatch = false;
  bool supported = true;
  bool wide = false;     // the text is WTF-8, and a match begins and ends between characters
  bool jsLines = false;  // lines end with \n, \r, U+2028 or U+2029
  int64_t (*setStep)(const void* set, const char* p) = nullptr;                 // bytes of the character at p, 0: not in it
  const void* (*nextLineEnd)(const char* p, const char* end) = nullptr;  // last byte of the next line end

  bool anchoredBol = false, anchoredMlBol = false, isPureLit = false, hasFirstMask = false;
  int firstSingleByte = -1;
  std::string prefix;
  std::string reqSub;
  size_t reqMinOff = 0, reqMaxOff = SIZE_MAX;
  uint64_t firstMask[4] = {0, 0, 0, 0};
  size_t minMatchLen = 0;

  mutable u32 execCount = 0;
  mutable u64 work = 0;  // of the matcher that interprets
  mutable bool jitTried = false;
  mutable VmReJitFn jitFn = nullptr;

  u32 addNode(VmReNode::Kind k) {
    u32 id = (u32)nodes.size();
    nodes.emplace_back();
    nodes.back().kind = k;
    return id;
  }

  static bool isAsciiLetter(u8 c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
  static u8 toLowerAscii(u8 c) { return (c >= 'A' && c <= 'Z') ? (u8)(c + 32) : c; }
  static void setBit(uint64_t m[4], u8 c) { m[c >> 6] |= 1ULL << (c & 63); }
  static bool testBit(const uint64_t m[4], u8 c) { return ((m[c >> 6] >> (c & 63)) & 1ULL) != 0; }
  // The bytes that a character of a leaf can begin with
  static void leafFirst(const VmReNode& n, uint64_t out[4]) {
    for (int i = 0; i < 4; i++)
      out[i] = n.mask[i] | n.part[i];
  }
  static bool masksDisjoint(const uint64_t a[4], const uint64_t b[4]) {
    return ((a[0] & b[0]) | (a[1] & b[1]) | (a[2] & b[2]) | (a[3] & b[3])) == 0;
  }
  static void wordMask(uint64_t out[4]) {
    out[0] = out[1] = out[2] = out[3] = 0;
    for (int c = '0'; c <= '9'; c++)
      setBit(out, (u8)c);
    for (int c = 'A'; c <= 'Z'; c++)
      setBit(out, (u8)c);
    for (int c = 'a'; c <= 'z'; c++)
      setBit(out, (u8)c);
    setBit(out, '_');
  }

  void fillLeafMask(VmReNode& n) const {
    if (n.kind == VmReNode::Lit) {
      std::memset(n.mask, 0, sizeof(n.mask));
      if (n.icase && isAsciiLetter(n.ch)) {
        u8 lo = toLowerAscii(n.ch);
        setBit(n.mask, lo);
        setBit(n.mask, (u8)(lo - 32));
      } else {
        setBit(n.mask, n.ch);
      }
    } else if (n.kind == VmReNode::Dot) {
      n.mask[0] = n.mask[1] = n.mask[2] = n.mask[3] = ~0ULL;
      if (!n.dotAll) {
        n.mask['\n' >> 6] &= ~(1ULL << ('\n' & 63));
        n.mask['\r' >> 6] &= ~(1ULL << ('\r' & 63));
      }
    }
  }

  void fuseNode(u32 idx, int depth) {
    if (depth > 128) {
      supported = false;
      return;
    }
    if (nodes[idx].kind == VmReNode::Lit || nodes[idx].kind == VmReNode::Dot) {
      fillLeafMask(nodes[idx]);
      return;
    }
    // Iterate by index because recursive fuseNode() calls may invoke addNode() and reallocate `nodes`.
    for (size_t ki = 0; ki < nodes[idx].kids.size(); ki++) {
      u32 k = nodes[idx].kids[ki];
      fuseNode(k, depth + 1);
    }
    if (!supported)
      return;
    if (nodes[idx].kind == VmReNode::Seq) {
      std::vector<u32> flat;
      for (u32 k : nodes[idx].kids) {
        if (nodes[k].kind == VmReNode::Empty)
          continue;
        if (nodes[k].kind == VmReNode::Seq)
          for (u32 sk : nodes[k].kids)
            flat.push_back(sk);
        else
          flat.push_back(k);
      }
      // Fuse adjacent Lit nodes with matching icase into LitStr
      std::vector<u32> fused;
      size_t i = 0;
      while (i < flat.size()) {
        if (nodes[flat[i]].kind == VmReNode::Lit && !nodes[flat[i]].back) {
          size_t j = i + 1;
          bool ic = nodes[flat[i]].icase;
          while (j < flat.size() && nodes[flat[j]].kind == VmReNode::Lit && nodes[flat[j]].icase == ic)
            j++;
          if (j - i >= 2) {
            u32 strOff = (u32)litPool.size();
            for (size_t t = i; t < j; t++) {
              u8 c = nodes[flat[t]].ch;
              litPool.push_back((char)(ic ? toLowerAscii(c) : c));
            }
            u32 sid = addNode(VmReNode::LitStr);
            nodes[sid].icase = ic;
            nodes[sid].strOff = strOff;
            nodes[sid].strLen = (u32)(j - i);
            fused.push_back(sid);
            i = j;
            continue;
          }
        }
        fused.push_back(flat[i++]);
      }
      if (fused.empty()) {
        nodes[idx].kind = VmReNode::Empty;
        nodes[idx].kids.clear();
      } else if (fused.size() == 1) {
        VmReNode single = std::move(nodes[fused[0]]);
        nodes[idx] = std::move(single);
      } else {
        nodes[idx].kids = std::move(fused);
      }
    } else if (nodes[idx].kind == VmReNode::Alt) {
      if (nodes[idx].kids.size() == 1) {
        VmReNode single = std::move(nodes[nodes[idx].kids[0]]);
        nodes[idx] = std::move(single);
        return;
      }
      // Fuse alternation of pure single-byte character matchers into one ClassMask
      bool allSingle = !nodes[idx].kids.empty();
      for (u32 k : nodes[idx].kids) {
        auto kk = nodes[k].kind;
        if ((kk != VmReNode::Lit && kk != VmReNode::Dot && kk != VmReNode::ClassMask) || nodes[k].wide) {
          allSingle = false;
          break;
        }
      }
      if (allSingle) {
        uint64_t merged[4] = {0, 0, 0, 0};
        for (u32 k : nodes[idx].kids)
          for (int w = 0; w < 4; w++)
            merged[w] |= nodes[k].mask[w];
        nodes[idx].kind = VmReNode::ClassMask;
        nodes[idx].kids.clear();
        std::memcpy(nodes[idx].mask, merged, sizeof(merged));
      }
    }
  }

  void analyzeNode(u32 idx, int depth) {
    if (depth > 128) {
      supported = false;
      return;
    }
    VmReNode& n = nodes[idx];
    for (u32 k : n.kids)
      analyzeNode(k, depth + 1);
    if (!supported)
      return;
    n.hasGroup = false;
    n.groupMask = n.refMask = 0;
    for (u32 k : n.kids)
      n.refMask |= nodes[k].refMask;
    n.canMatchEmpty = false;
    n.isSingleByte = false;
    n.minBytes = 0;
    n.maxBytes = 0;
    switch (n.kind) {
    case VmReNode::Empty:
    case VmReNode::Bol:
    case VmReNode::Eol:
    case VmReNode::WordB:
      n.canMatchEmpty = true;
      break;
    case VmReNode::Backref:
      n.canMatchEmpty = true;
      n.maxBytes = SIZE_MAX;
      for (u32 g : n.refs)
        n.refMask |= 1ULL << g;
      break;
    case VmReNode::Lit:
    case VmReNode::Dot:
    case VmReNode::ClassMask:
      n.isSingleByte = !n.back;
      n.minBytes = 1;
      n.maxBytes = n.wide ? 4 : 1;
      break;
    case VmReNode::LitStr:
      n.minBytes = n.maxBytes = n.strLen;
      n.canMatchEmpty = (n.strLen == 0);
      break;
    case VmReNode::Seq:
      n.canMatchEmpty = true;
      for (u32 k : n.kids) {
        const VmReNode& kn = nodes[k];
        n.hasGroup |= kn.hasGroup;
        n.groupMask |= kn.groupMask;
        n.canMatchEmpty &= kn.canMatchEmpty;
        n.minBytes += kn.minBytes;
        n.maxBytes = (n.maxBytes == SIZE_MAX || kn.maxBytes == SIZE_MAX) ? SIZE_MAX : (n.maxBytes + kn.maxBytes);
      }
      break;
    case VmReNode::Alt:
      n.minBytes = n.kids.empty() ? 0 : SIZE_MAX;
      for (u32 k : n.kids) {
        const VmReNode& kn = nodes[k];
        n.hasGroup |= kn.hasGroup;
        n.groupMask |= kn.groupMask;
        n.canMatchEmpty |= kn.canMatchEmpty;
        n.minBytes = std::min(n.minBytes, kn.minBytes);
        n.maxBytes = (n.maxBytes == SIZE_MAX || kn.maxBytes == SIZE_MAX) ? SIZE_MAX : std::max(n.maxBytes, kn.maxBytes);
      }
      break;
    case VmReNode::Rep: {
      const VmReNode& kn = nodes[n.kids[0]];
      n.hasGroup = kn.hasGroup;
      n.groupMask = kn.groupMask;
      n.canMatchEmpty = (n.minR == 0) || kn.canMatchEmpty;
      n.minBytes = kn.minBytes * (size_t)n.minR;
      n.maxBytes = (n.maxR == UINT32_MAX || kn.maxBytes == SIZE_MAX) ? SIZE_MAX : (kn.maxBytes * (size_t)n.maxR);
      break;
    }
    case VmReNode::Group: {
      const VmReNode& kn = nodes[n.kids[0]];
      n.hasGroup = true;
      n.groupMask = kn.groupMask | (n.grpIdx > 0 && n.grpIdx <= kMaxGroups ? (1ULL << n.grpIdx) : 0ULL);
      n.canMatchEmpty = kn.canMatchEmpty;
      n.minBytes = kn.minBytes;
      n.maxBytes = kn.maxBytes;
      break;
    }
    case VmReNode::Look: {
      const VmReNode& kn = nodes[n.kids[0]];
      n.hasGroup = kn.hasGroup;
      n.groupMask = kn.groupMask;
      n.canMatchEmpty = true;
      break;
    }
    }
  }

  bool mustStartAtBol(u32 idx, int d = 0) const {
    if (d > 16)
      return false;
    const VmReNode& n = nodes[idx];
    if (n.kind == VmReNode::Bol)
      return !n.multiline;
    if (n.kind == VmReNode::Seq && !n.kids.empty())
      return mustStartAtBol(n.kids[0], d + 1);
    if ((n.kind == VmReNode::Group || (n.kind == VmReNode::Look && !n.neg && !nodes[n.kids[0]].back)) && !n.kids.empty())
      return mustStartAtBol(n.kids[0], d + 1);
    if (n.kind == VmReNode::Alt && !n.kids.empty()) {
      for (u32 k : n.kids)
        if (!mustStartAtBol(k, d + 1))
          return false;
      return true;
    }
    return false;
  }

  bool mustStartAtMlBol(u32 idx, int d = 0) const {
    if (d > 16)
      return false;
    const VmReNode& n = nodes[idx];
    if (n.kind == VmReNode::Bol)
      return n.multiline;
    if (n.kind == VmReNode::Seq && !n.kids.empty())
      return mustStartAtMlBol(n.kids[0], d + 1);
    if ((n.kind == VmReNode::Group || (n.kind == VmReNode::Look && !n.neg && !nodes[n.kids[0]].back)) && !n.kids.empty())
      return mustStartAtMlBol(n.kids[0], d + 1);
    if (n.kind == VmReNode::Alt && !n.kids.empty()) {
      for (u32 k : n.kids)
        if (!mustStartAtMlBol(k, d + 1))
          return false;
      return true;
    }
    return false;
  }

  bool extractPrefixRec(u32 idx, std::string& out, bool& pureLit, int d = 0) const {
    if (d > 32) {
      pureLit = false;
      return false;
    }
    const VmReNode& n = nodes[idx];
    if (n.kind == VmReNode::Lit) {
      if (!n.icase || !isAsciiLetter(n.ch)) {
        out.push_back((char)n.ch);
        return true;
      }
      pureLit = false;
      return false;
    }
    if (n.kind == VmReNode::LitStr) {
      for (u32 i = 0; i < n.strLen; i++) {
        u8 c = (u8)litPool[n.strOff + i];
        if (n.icase && isAsciiLetter(c)) {
          pureLit = false;
          return false;
        }
        out.push_back((char)c);
      }
      return true;
    }
    if (n.kind == VmReNode::WordB || n.kind == VmReNode::Bol) {
      pureLit = false;
      return true;
    }
    if (n.kind == VmReNode::Group && !n.kids.empty()) {
      pureLit = false;
      return extractPrefixRec(n.kids[0], out, pureLit, d + 1);
    }
    if (n.kind == VmReNode::Seq) {
      for (u32 k : n.kids)
        if (!extractPrefixRec(k, out, pureLit, d + 1))
          return false;
      return true;
    }
    if (n.kind == VmReNode::Rep && !n.kids.empty() && n.minR >= 1) {
      const VmReNode& kn = nodes[n.kids[0]];
      if (kn.kind == VmReNode::Lit && (!kn.icase || !isAsciiLetter(kn.ch))) {
        u32 rep = std::min<u32>(n.minR, 32u);
        out.append(rep, (char)kn.ch);
        if (n.minR != n.maxR || n.minR > 32u)
          pureLit = false;
        return n.minR == n.maxR && n.minR <= 32u;
      }
    }
    pureLit = false;
    return false;
  }

  void extractReqSubTop(u32 idx) {
    u32 cur = idx;
    while (nodes[cur].kind == VmReNode::Group && !nodes[cur].kids.empty())
      cur = nodes[cur].kids[0];
    if (nodes[cur].kind != VmReNode::Seq)
      return;
    size_t offMin = 0, offMax = 0;
    std::string run;
    size_t runMin = 0, runMax = 0;
    auto flushRun = [&]() {
      if (run.empty())
        return;
      bool better = reqSub.empty() || (run.size() > reqSub.size()) ||
                    (run.size() == reqSub.size() && runMax < reqMaxOff);
      if (better) {
        reqSub = run;
        reqMinOff = runMin;
        reqMaxOff = runMax;
      }
      run.clear();
    };
    for (u32 k : nodes[cur].kids) {
      u32 u = k;
      while (nodes[u].kind == VmReNode::Group && !nodes[u].kids.empty())
        u = nodes[u].kids[0];
      const VmReNode& un = nodes[u];
      if (un.kind == VmReNode::Lit && (!un.icase || !isAsciiLetter(un.ch))) {
        if (run.empty()) {
          runMin = offMin;
          runMax = offMax;
        }
        run.push_back((char)un.ch);
        offMin += 1;
        if (offMax != SIZE_MAX)
          offMax += 1;
      } else if (un.kind == VmReNode::LitStr) {
        for (u32 i = 0; i < un.strLen; i++) {
          u8 c = (u8)litPool[un.strOff + i];
          if (!un.icase || !isAsciiLetter(c)) {
            if (run.empty()) {
              runMin = offMin;
              runMax = offMax;
            }
            run.push_back((char)c);
          } else {
            flushRun();
          }
          offMin += 1;
          if (offMax != SIZE_MAX)
            offMax += 1;
        }
      } else {
        flushRun();
        offMin += nodes[k].minBytes;
        offMax = (offMax == SIZE_MAX || nodes[k].maxBytes == SIZE_MAX) ? SIZE_MAX : (offMax + nodes[k].maxBytes);
      }
    }
    flushRun();
  }

  // Compute set of bytes that MUST appear first when matching node `idx`; false if it can match nothing
  bool computeFirstMaskRec(u32 idx, uint64_t out[4], int d = 0) const {
    if (d > 32)
      return false;
    const VmReNode& n = nodes[idx];
    if (n.isSingleByte) {
      for (int i = 0; i < 4; i++)
        out[i] |= n.mask[i] | n.part[i];
      return true;
    }
    if (n.kind == VmReNode::LitStr && n.strLen > 0) {
      u8 c = (u8)litPool[n.strOff];
      if (n.icase && isAsciiLetter(c)) {
        u8 lo = toLowerAscii(c);
        setBit(out, lo);
        setBit(out, (u8)(lo - 32));
      } else {
        setBit(out, c);
      }
      return true;
    }
    if (n.kind == VmReNode::Group && !n.kids.empty())
      return computeFirstMaskRec(n.kids[0], out, d + 1);
    if (n.kind == VmReNode::Rep && !n.kids.empty())
      return n.minR >= 1 ? computeFirstMaskRec(n.kids[0], out, d + 1) : false;
    if (n.kind == VmReNode::Alt && !n.kids.empty()) {
      uint64_t acc[4] = {0, 0, 0, 0};
      for (u32 k : n.kids) {
        uint64_t sub[4] = {0, 0, 0, 0};
        if (!computeFirstMaskRec(k, sub, d + 1))
          return false;
        for (int i = 0; i < 4; i++)
          acc[i] |= sub[i];
      }
      for (int i = 0; i < 4; i++)
        out[i] |= acc[i];
      return true;
    }
    return n.kind == VmReNode::Seq && computeSeqFirst(n.kids.data(), n.kids.size(), out, d + 1);
  }
  // The same of nodes one after the other. What only looks at the text can but take bytes away
  bool computeSeqFirst(const u32* ids, size_t count, uint64_t out[4], int d = 0) const {
    for (size_t i = 0; i < count; i++) {
      const VmReNode& kn = nodes[ids[i]];
      if (kn.kind == VmReNode::Empty || kn.kind == VmReNode::Bol || kn.kind == VmReNode::Eol || kn.kind == VmReNode::WordB || kn.kind == VmReNode::Look)
        continue;
      const bool skips = kn.kind == VmReNode::Rep && kn.minR == 0;
      if (!computeFirstMaskRec(skips ? kn.kids[0] : ids[i], out, d + 1))
        return false;
      if (!skips)
        return true;
    }
    return false;
  }

  void prepare() {
    if (!supported || nodes.empty() || nodes.size() > kMaxNodes || ngroups > kMaxGroups) {
      supported = false;
      return;
    }
    fuseNode(root, 0);
    if (!supported || nodes.size() > kMaxNodes) {
      supported = false;
      return;
    }
    analyzeNode(root, 0);
    if (!supported)
      return;
    minMatchLen = nodes[root].minBytes;
    anchoredBol = mustStartAtBol(root);
    anchoredMlBol = !anchoredBol && mustStartAtMlBol(root);
    bool pure = (ngroups == 0);
    prefix.clear();
    extractPrefixRec(root, prefix, pure);
    isPureLit = pure && !prefix.empty();
    reqSub.clear();
    reqMinOff = 0;
    reqMaxOff = SIZE_MAX;
    hasFirstMask = false;
    firstSingleByte = -1;
    std::memset(firstMask, 0, sizeof(firstMask));
    if (!isPureLit) {
      extractReqSubTop(root);
      if (reqSub.size() <= prefix.size())
        reqSub.clear();
      if (prefix.empty() && minMatchLen > 0 && computeFirstMaskRec(root, firstMask)) {
        if (~(firstMask[0] & firstMask[1] & firstMask[2] & firstMask[3]) != 0) {
          hasFirstMask = true;
          int pop = __builtin_popcountll(firstMask[0]) + __builtin_popcountll(firstMask[1]) +
                    __builtin_popcountll(firstMask[2]) + __builtin_popcountll(firstMask[3]);
          if (pop == 1) {
            for (int w = 0; w < 4; w++)
              if (firstMask[w])
                firstSingleByte = w * 64 + __builtin_ctzll(firstMask[w]);
          }
        }
      }
    }
  }
};

struct VmReJitPool {
  JitCodeCache cache;
  std::vector<std::unique_ptr<JitImage>> fallbackImgs;
  std::mutex mu;  // for fallbackImgs
};

inline VmReJitPool& vmReJitPool() {
  // Not left to the compiler, -fno-threadsafe-statics is in use
  static std::once_flag once;
  static VmReJitPool* pool;
  std::call_once(once, [] { pool = new VmReJitPool(); });
  return *pool;
}

inline const void* vmReHostMemchr(const void* s, int c, size_t n) { return std::memchr(s, c, n); }
inline const void* vmReHostMemmem(const void* h, size_t hl, const void* nd, size_t nl) {
  const size_t at = vmFind({(const char*)h, hl}, {(const char*)nd, nl});
  return at == std::string_view::npos ? nullptr : (const char*)h + at;
}

struct VmReJitBuilder {
  // Disjoint TBAA classes for stack slots and regex buffers
  enum ReTbaa : u8 {
    TC_RE_SP = 40,
    TC_RE_POS = 41,
    TC_RE_LIM = 42,
    TC_RE_BTTOP = 43,
    TC_RE_BUDGET = 44,
    TC_RE_BTBUF = 45,
    TC_RE_STATE = 46,
    TC_RE_LA = 47,
    TC_RE_GRPS = 48,
    TC_RE_REQ = 49,
  };
  static constexpr u32 kBtWords = 2048;
  static constexpr i64 kInitBudget = 200000;

  const VmReProg& prog;
  IRModule& M;
  const Target& T;
  Vec<JitSym>& syms;
  IRFunc* f = nullptr;
  VmIRBuilder B{nullptr};

  // Entry-block arguments and stack slots
  Inst *argS = nullptr, *argLen = nullptr, *argFrom = nullptr, *argMode = nullptr, *argGrps = nullptr;
  Inst *spSlot = nullptr, *posSlot = nullptr, *limSlot = nullptr, *reqHitSlot = nullptr;
  Inst *btTopSlot = nullptr, *budgetSlot = nullptr, *btBufSlot = nullptr, *repStateSlot = nullptr, *laSlot = nullptr;

  Block *entryB = nullptr, *acceptB = nullptr, *attemptFailB = nullptr, *btPopB = nullptr, *fallbackB = nullptr,
        *retNoMatchB = nullptr;

  bool needsBt = false;
  bool usesRepState = false;
  u32 numRepStates = 0;
  u32 numLaSlots = 0;
  u32 memchrFn = UINT32_MAX, memmemFn = UINT32_MAX, setStepFn = UINT32_MAX, nextLineFn = UINT32_MAX;

  struct MaskGlob {
    uint64_t m[4];
    u32 gIdx;
  };
  std::vector<MaskGlob> maskGlobs;
  std::vector<std::pair<i64, Block*>> btCases;

  VmReJitBuilder(const VmReProg& p, IRModule& mod, const Target& tgt, Vec<JitSym>& hostSyms)
      : prog(p), M(mod), T(tgt), syms(hostSyms) {}

  u32 getMemchr() {
    if (memchrFn == UINT32_MAX) {
      const void* (*mc)(const void*, int, size_t) = &vmReHostMemchr;
      memchrFn = vmRegHost(M, syms, "__vmre_memchr", (void*)mc, IT_W, {IT_W, IT_W, IT_W}, true);
    }
    return memchrFn;
  }
  u32 getMemmem() {
    if (memmemFn == UINT32_MAX)
      memmemFn = vmRegHost(M, syms, "__vmre_memmem", (void*)&vmReHostMemmem, IT_W, {IT_W, IT_W, IT_W, IT_W}, true);
    return memmemFn;
  }

  u32 getSetStep() {
    if (setStepFn == UINT32_MAX)
      setStepFn = vmRegHost(M, syms, "__vmre_setstep", (void*)prog.setStep, IT_W, {IT_W, IT_W}, true);
    return setStepFn;
  }
  u32 getNextLineEnd() {
    if (nextLineFn == UINT32_MAX)
      nextLineFn = vmRegHost(M, syms, "__vmre_nextline", (void*)prog.nextLineEnd, IT_W, {IT_W, IT_W}, true);
    return nextLineFn;
  }

  u32 addRoData(const void* data, size_t sz, u32 align = 8) {
    u32 gIdx = M.globals.n;
    std::string nm = "__vmre_ro_" + std::to_string(gIdx);
    Global g;
    g.name = strtab.intern(nm.c_str());
    g.sect = Global::RODATA;
    g.align = align;
    g.size = sz;
    g.data.resize((u32)sz);
    std::memcpy(g.data.p, data, sz);
    M.globals.push(std::move(g));
    return gIdx;
  }

  u32 getMaskGlob(const uint64_t m[4]) {
    for (const auto& e : maskGlobs)
      if (std::memcmp(e.m, m, 32) == 0)
        return e.gIdx;
    u32 gIdx = 0;
    if (T.wordBits() == 32) {
      u32 w32[8];
      for (int i = 0; i < 4; i++) {
        w32[2 * i] = (u32)m[i];
        w32[2 * i + 1] = (u32)(m[i] >> 32);
      }
      gIdx = addRoData(w32, 32, 4);
    } else {
      gIdx = addRoData(m, 32, 8);
    }
    maskGlobs.push_back({{m[0], m[1], m[2], m[3]}, gIdx});
    return gIdx;
  }

  Inst* globalAddr(Block* b, u32 gIdx) const {
    Inst* g = f->emitEnd(b, Op::Global, IT_W);
    g->imm = gIdx;
    return g;
  }

  Inst* ldSp(Block* b) const { return B.ldPtr(b, spSlot, TC_RE_SP); }
  void stSp(Block* b, Inst* v) const { B.stPtr(b, spSlot, v, TC_RE_SP); }
  void retEnd(Block* b, Inst* endP) const { B.ret(b, kVmIs64 ? endP : B.zext64(b, endP)); }
  void retConst(Block* b, i64 v) const { B.ret(b, B.cVal(b, v)); }

  // Emit byte membership test returning 0/1 in IT_W
  Inst* emitTestMask(Block* b, Inst* ch, const uint64_t m[4]) {
    uint64_t inv[4] = {~m[0], ~m[1], ~m[2], ~m[3]};
    auto collectRuns = [](const uint64_t bits[4], std::vector<std::pair<u32, u32>>& runs) {
      int c = 0;
      while (c < 256) {
        if (!VmReProg::testBit(bits, (u8)c)) {
          c++;
          continue;
        }
        int lo = c;
        while (c < 256 && VmReProg::testBit(bits, (u8)c))
          c++;
        runs.push_back({(u32)lo, (u32)(c - 1)});
      }
    };
    std::vector<std::pair<u32, u32>> posRuns, negRuns;
    collectRuns(m, posRuns);
    collectRuns(inv, negRuns);
    if (posRuns.empty())
      return B.cW(b, 0);
    if (negRuns.empty())
      return B.cW(b, 1);

    // Special case: single ASCII case-insensitive letter [aA]
    if (posRuns.size() == 2 && posRuns[0].first == posRuns[0].second && posRuns[1].first == posRuns[1].second &&
        posRuns[0].first >= 'A' && posRuns[0].first <= 'Z' && posRuns[1].first == posRuns[0].first + 32)
      return B.cmp(b, Op::Eq, B.bin(b, Op::Or, IT_W, ch, B.cW(b, 32)), B.cW(b, (i64)posRuns[1].first));

    bool useNeg = negRuns.size() < posRuns.size();
    const auto& runs = useNeg ? negRuns : posRuns;
    if (runs.size() <= 3) {
      Inst* acc = nullptr;
      for (auto [lo, hi] : runs) {
        Inst* cond = nullptr;
        if (lo == hi)
          cond = B.cmp(b, Op::Eq, ch, B.cW(b, (i64)lo));
        else if (lo == 0)
          cond = B.cmp(b, Op::LeU, ch, B.cW(b, (i64)hi));
        else
          cond = B.cmp(b, Op::LeU, B.bin(b, Op::Sub, IT_W, ch, B.cW(b, (i64)lo)), B.cW(b, (i64)(hi - lo)));
        acc = acc ? B.bin(b, Op::Or, IT_W, acc, cond) : cond;
      }
      return useNeg ? B.cmp(b, Op::Eq, acc, B.cW(b, 0)) : acc;
    }

    // Single word mask (zero memory loads)
    if (T.wordBits() == 64) {
      auto trySingleWord = [&](const uint64_t bits[4], bool negate) -> Inst* {
        int nz = -1;
        for (int w = 0; w < 4; w++) {
          if (bits[w]) {
            if (nz >= 0)
              return nullptr;
            nz = w;
          }
        }
        if (nz < 0)
          return nullptr;
        Inst* idx = nz == 0 ? ch : B.bin(b, Op::Sub, IT_W, ch, B.cW(b, (i64)(nz * 64)));
        Inst* inR = B.cmp(b, Op::LtU, idx, B.cW(b, 64));
        Inst* bit = B.bin(b, Op::And, IT_W, B.bin(b, Op::ShrL, IT_W, B.cW(b, (i64)bits[nz]), idx), B.cW(b, 1));
        Inst* hit = B.bin(b, Op::And, IT_W, inR, bit);
        return negate ? B.cmp(b, Op::Eq, hit, B.cW(b, 0)) : hit;
      };
      if (Inst* sw = trySingleWord(m, false))
        return sw;
      if (Inst* sw = trySingleWord(inv, true))
        return sw;
    } else if (T.wordBits() == 32) {
      auto trySingleWord32 = [&](const uint64_t bits[4], bool negate) -> Inst* {
        u32 w32[8];
        int nz = -1;
        for (int i = 0; i < 4; i++) {
          w32[2 * i] = (u32)bits[i];
          w32[2 * i + 1] = (u32)(bits[i] >> 32);
        }
        for (int w = 0; w < 8; w++) {
          if (w32[w]) {
            if (nz >= 0)
              return nullptr;
            nz = w;
          }
        }
        if (nz < 0)
          return nullptr;
        Inst* idx = nz == 0 ? ch : B.bin(b, Op::Sub, IT_W, ch, B.cW(b, (i64)(nz * 32)));
        Inst* inR = B.cmp(b, Op::LtU, idx, B.cW(b, 32));
        Inst* bit = B.bin(b, Op::And, IT_W, B.bin(b, Op::ShrL, IT_W, B.cW(b, (i64)w32[nz]), idx), B.cW(b, 1));
        Inst* hit = B.bin(b, Op::And, IT_W, inR, bit);
        return negate ? B.cmp(b, Op::Eq, hit, B.cW(b, 0)) : hit;
      };
      if (Inst* sw = trySingleWord32(m, false))
        return sw;
      if (Inst* sw = trySingleWord32(inv, true))
        return sw;
    }

    // General 256-bit RODATA bitmask lookup
    u32 gIdx = getMaskGlob(m);
    Inst* base = globalAddr(b, gIdx);
    if (T.wordBits() == 32) {
      Inst* wIdx = B.bin(b, Op::ShrL, IT_W, ch, B.cW(b, 5));
      Inst* word = B.ld(b, B.elemPtr(b, base, wIdx, 2), IT_W, TC_RO, 4);
      Inst* bIdx = B.bin(b, Op::And, IT_W, ch, B.cW(b, 31));
      return B.bin(b, Op::And, IT_W, B.bin(b, Op::ShrL, IT_W, word, bIdx), B.cW(b, 1));
    }
    Inst* wIdx = B.bin(b, Op::ShrL, IT_W, ch, B.cW(b, 6));
    Inst* word = B.ld(b, B.elemPtr(b, base, wIdx, 3), IT_W, TC_RO, 8);
    Inst* bIdx = B.bin(b, Op::And, IT_W, ch, B.cW(b, 63));
    return B.bin(b, Op::And, IT_W, B.bin(b, Op::ShrL, IT_W, word, bIdx), B.cW(b, 1));
  }

  Inst* isByte(Block* b, Inst* c, i64 v) const { return B.cmp(b, Op::Eq, c, B.cW(b, v)); }

  // Whether c, the byte before or at sp, belongs to the end of a line
  void emitLineEnd(Block* b, Inst* c, Inst* sp, bool before, Block* yesB, Block* noB) {
    if (!prog.jsLines) {
      B.condBr(b, isByte(b, c, '\n'), yesB, noB);
      return;
    }
    Inst* ascii = B.bin(b, Op::Or, IT_W, isByte(b, c, '\n'), isByte(b, c, '\r'));
    if (!prog.wide) {
      B.condBr(b, ascii, yesB, noB);
      return;
    }
    // U+2028 and U+2029 are E2 80 A8 and E2 80 A9
    Block *bMore = f->newBlock(nullptr), *bAll = f->newBlock(nullptr);
    B.condBr(b, ascii, yesB, bMore);
    Inst* room = before ? B.cmp(bMore, Op::LeU, B.cW(bMore, 3), sp)
                        : B.cmp(bMore, Op::LeU, B.bin(bMore, Op::Add, IT_W, sp, B.cW(bMore, 3)), argLen);
    B.condBr(bMore, B.bin(bMore, Op::And, IT_W, room, B.cmp(bMore, Op::LeU, B.cW(bMore, 0x80), c)), bAll, noB);
    Inst* at = B.bin(bAll, Op::Add, IT_W, argS, sp);
    Inst* b0 = B.ldOff(bAll, at, before ? -3 : 0, IT_W, TC_ANY, 1, false);
    Inst* b1 = B.ldOff(bAll, at, before ? -2 : 1, IT_W, TC_ANY, 1, false);
    Inst* b2 = B.ldOff(bAll, at, before ? -1 : 2, IT_W, TC_ANY, 1, false);
    Inst* hit = B.bin(bAll, Op::And, IT_W, isByte(bAll, b0, 0xe2), isByte(bAll, b1, 0x80));
    hit = B.bin(bAll, Op::And, IT_W, hit, isByte(bAll, B.bin(bAll, Op::Or, IT_W, b2, B.cW(bAll, 1)), 0xa9));
    B.condBr(bAll, hit, yesB, noB);
  }

  static bool anyBit(const uint64_t m[4]) { return (m[0] | m[1] | m[2] | m[3]) != 0; }

  // Where the character at p ends if it belongs to a leaf that is `wide`; p is within the text, b goes on after it
  Inst* emitWideStep(Block*& b, Inst* p, const VmReNode& n, Block* failB) {
    Inst* ch = B.ld(b, B.bin(b, Op::Add, IT_W, argS, p), IT_W, TC_ANY, 1, false);
    const bool part = anyBit(n.part);
    Block *bFull = f->newBlock(nullptr), *bRest = part ? f->newBlock(nullptr) : failB;
    B.condBr(b, emitTestMask(b, ch, n.mask), bFull, bRest);
    Inst* len = B.cW(bFull, 1);
    for (i64 lead : {0xc0, 0xe0, 0xf0})
      len = B.bin(bFull, Op::Add, IT_W, len, B.cmp(bFull, Op::LeU, B.cW(bFull, lead), ch));
    Inst* pFull = B.bin(bFull, Op::Add, IT_W, p, len);
    if (!part) {
      b = bFull;
      return pFull;
    }
    Block *bCall = f->newBlock(nullptr), *bPart = f->newBlock(nullptr), *bJoin = f->newBlock(nullptr);
    B.br(bFull, bJoin);
    B.condBr(bRest, emitTestMask(bRest, ch, n.part), bCall, failB);
    Inst* step = emitSetStep(bCall, p, ch, n, bPart, failB);
    Inst* pPart = B.bin(bPart, Op::Add, IT_W, p, step);
    B.br(bPart, bJoin);
    b = bJoin;
    return B.phi2(bJoin, IT_W, pFull, pPart);
  }
  // The bytes of the character at p, which begins with ch, if it is in the set
  Inst* emitSetStep(Block* b, Inst* p, Inst* ch, const VmReNode& n, Block* yesB, Block* noB) {
    Inst* at = B.bin(b, Op::Add, IT_W, argS, p);
    if (n.tails.empty() || T.wordBits() < 64) {
      Inst* step = B.call(b, getSetStep(), IT_W, {B.cW(b, (i64)(uintptr_t)n.set), at});
      B.condBr(b, B.cmp(b, Op::Ne, step, B.cW(b, 0)), yesB, noB);
      return step;
    }
    const u32 len = n.tails[0].bytes;
    Inst* step = B.cW(b, (i64)len);
    Block* bIn = f->newBlock(nullptr);
    B.condBr(b, B.cmp(b, Op::LeU, B.bin(b, Op::Add, IT_W, p, step), argLen), bIn, noB);
    Inst* key = ch;
    for (u32 i = 1; i + 1 < len; i++)
      key = B.bin(bIn, Op::Or, IT_W, B.bin(bIn, Op::Shl, IT_W, key, B.cW(bIn, 8)), B.ldOff(bIn, at, i, IT_W, TC_ANY, 1, false));
    Inst* last = B.bin(bIn, Op::Xor, IT_W, B.ldOff(bIn, at, len - 1, IT_W, TC_ANY, 1, false), B.cW(bIn, 0x80));
    Inst* bits = B.cW(bIn, 0);
    for (const VmReTail& t : n.tails)
      bits = B.sel(bIn, B.cmp(bIn, Op::Eq, key, B.cW(bIn, (i64)t.key)), B.cW(bIn, (i64)t.last), bits);
    Inst* hit = B.bin(bIn, Op::And, IT_W, B.bin(bIn, Op::ShrL, IT_W, bits, B.bin(bIn, Op::And, IT_W, last, B.cW(bIn, 63))), B.cW(bIn, 1));
    B.condBr(bIn, B.bin(bIn, Op::And, IT_W, hit, B.cmp(bIn, Op::LtU, last, B.cW(bIn, 64))), yesB, noB);
    return step;
  }

  // The same as emitSingleByteRep() for a leaf that is `wide`: limits count characters, a step back goes over one
  Block* emitWideRep(Block* b, Block* nextB, Block* failB, const VmReNode& r, const VmReNode& atom, const u32* follow,
                     size_t followN, bool tailEnd) {
    auto inside = [&](Block*& at, Inst* p, Block* endB) {
      Block* bIn = f->newBlock(nullptr);
      B.condBr(at, B.cmp(at, Op::LtU, p, argLen), bIn, endB, VM_PROB_LIKELY);
      at = bIn;
    };
    if (r.minR > 0 && r.minR <= 3) {
      for (u32 k = 0; k < r.minR; k++) {
        Inst* sp = ldSp(b);
        inside(b, sp, failB);
        Inst* q = emitWideStep(b, sp, atom, failB);
        stSp(b, q);
      }
    } else if (r.minR > 0) {
      Inst *sp0 = ldSp(b), *zero = B.cW(b, 0);
      Block *bHdr = f->newBlock(nullptr), *bDone = f->newBlock(nullptr);
      B.br(b, bHdr);
      Inst *pPhi = f->emitEnd(bHdr, Op::Phi, IT_W), *nPhi = f->emitEnd(bHdr, Op::Phi, IT_W);
      addArg(pPhi, sp0);
      addArg(nPhi, zero);
      Block* at = bHdr;
      inside(at, pPhi, failB);
      Inst* q = emitWideStep(at, pPhi, atom, failB);
      Inst* n1 = B.bin(at, Op::Add, IT_W, nPhi, B.cW(at, 1));
      B.condBr(at, B.cmp(at, Op::LtU, n1, B.cW(at, (i64)r.minR)), bHdr, bDone, VM_PROB_LOOP);
      addArg(pPhi, q);
      addArg(nPhi, n1);
      stSp(bDone, q);
      b = bDone;
    }
    if (r.minR == r.maxR) {
      B.br(b, nextB);
      return b;
    }

    const bool bounded = r.maxR != UINT32_MAX;
    const i64 extra = (i64)r.maxR - (i64)r.minR;
    Inst* minPos = ldSp(b);
    if (r.lazy) {
      // Frame: how many more characters it may take, where it is
      Block* bHandler = f->newBlock(nullptr);
      const i64 stId = allocState(bHandler);
      b = emitBtPush3(b, B.cW(b, bounded ? extra : 0), minPos, stId);
      B.br(b, nextB);

      Inst* top = B.ldPtr(bHandler, btTopSlot, TC_RE_BTTOP);
      Inst* curP = B.elemPtr(bHandler, btBufSlot, B.bin(bHandler, Op::Sub, IT_W, top, B.cW(bHandler, 1)), kVmPtrShift);
      Inst* cntP = B.elemPtr(bHandler, btBufSlot, B.bin(bHandler, Op::Sub, IT_W, top, B.cW(bHandler, 2)), kVmPtrShift);
      Inst *cur = B.ldPtr(bHandler, curP, TC_RE_BTBUF), *left = B.ldPtr(bHandler, cntP, TC_RE_BTBUF);
      Block *bNoMore = f->newBlock(nullptr), *bKeep = f->newBlock(nullptr), *bGo = f->newBlock(nullptr);
      Block* at = bHandler;
      inside(at, cur, bNoMore);
      Inst* q = emitWideStep(at, cur, atom, bNoMore);
      B.stPtr(bNoMore, btTopSlot, B.bin(bNoMore, Op::Sub, IT_W, top, B.cW(bNoMore, 2)), TC_RE_BTTOP);
      B.br(bNoMore, btPopB);
      stSp(at, q);
      Inst* left1 = B.bin(at, Op::Sub, IT_W, left, B.cW(at, 1));
      if (bounded) {
        Block* bPop = f->newBlock(nullptr);
        B.condBr(at, B.cmp(at, Op::Ne, left1, B.cW(at, 0)), bKeep, bPop);
        B.stPtr(bPop, btTopSlot, B.bin(bPop, Op::Sub, IT_W, top, B.cW(bPop, 2)), TC_RE_BTTOP);
        B.br(bPop, bGo);
      } else {
        B.br(at, bKeep);
      }
      B.stPtr(bKeep, curP, q, TC_RE_BTBUF);
      B.stPtr(bKeep, cntP, left1, TC_RE_BTBUF);
      B.stPtr(bKeep, btTopSlot, B.bin(bKeep, Op::Add, IT_W, top, B.cW(bKeep, 1)), TC_RE_BTTOP);
      B.br(bKeep, bGo);
      B.br(bGo, nextB);
      return b;
    }

    Block *bHdr = f->newBlock(nullptr), *bExit = f->newBlock(nullptr);
    Inst* zero = bounded ? B.cW(b, 0) : nullptr;
    B.br(b, bHdr);
    Inst* pPhi = f->emitEnd(bHdr, Op::Phi, IT_W);
    addArg(pPhi, minPos);
    Block* at = bHdr;
    if (bounded) {
      Inst* nPhi = f->emitEnd(bHdr, Op::Phi, IT_W);
      addArg(nPhi, zero);
      Block* bIn = f->newBlock(nullptr);
      B.condBr(at, B.cmp(at, Op::LtU, nPhi, B.cW(at, extra)), bIn, bExit, VM_PROB_LOOP);
      at = bIn;
      inside(at, pPhi, bExit);
      Inst* q = emitWideStep(at, pPhi, atom, bExit);
      Inst* n1 = B.bin(at, Op::Add, IT_W, nPhi, B.cW(at, 1));
      B.br(at, bHdr);
      addArg(pPhi, q);
      addArg(nPhi, n1);
    } else {
      // Byte by byte: what follows the first byte of a character that is taken is taken as well
      uint64_t loop[4] = {atom.mask[0], atom.mask[1], atom.mask[2] | ~0ULL, atom.mask[3]};
      inside(at, pPhi, bExit);
      Inst* ch = B.ld(at, B.bin(at, Op::Add, IT_W, argS, pPhi), IT_W, TC_ANY, 1, false);
      Inst* p1 = B.bin(at, Op::Add, IT_W, pPhi, B.cW(at, 1));
      const bool part = anyBit(atom.part);
      Block* bRest = part ? f->newBlock(nullptr) : bExit;
      B.condBr(at, emitTestMask(at, ch, loop), bHdr, bRest, VM_PROB_LOOP);
      addArg(pPhi, p1);
      if (part) {
        Block *bCall = f->newBlock(nullptr), *bOn = f->newBlock(nullptr);
        B.condBr(bRest, emitTestMask(bRest, ch, atom.part), bCall, bExit);
        Inst* step = emitSetStep(bCall, pPhi, ch, atom, bOn, bExit);
        Inst* p2 = B.bin(bOn, Op::Add, IT_W, pPhi, step);
        B.br(bOn, bHdr);
        addArg(pPhi, p2);
      }
    }
    stSp(bExit, pPhi);
    if (isPossessiveFollow(atom, follow, followN, tailEnd)) {
      B.br(bExit, nextB);
      return bExit;
    }

    // Frame: the least position, the one tried last
    Block *bPush = f->newBlock(nullptr), *bGoNext = f->newBlock(nullptr), *bHandler = f->newBlock(nullptr);
    const i64 stId = allocState(bHandler);
    B.condBr(bExit, B.cmp(bExit, Op::LtU, minPos, pPhi), bPush, bGoNext);
    bPush = emitBtPush3(bPush, minPos, pPhi, stId);
    B.br(bPush, bGoNext);
    B.br(bGoNext, nextB);

    Inst* top = B.ldPtr(bHandler, btTopSlot, TC_RE_BTTOP);
    Inst* curP = B.elemPtr(bHandler, btBufSlot, B.bin(bHandler, Op::Sub, IT_W, top, B.cW(bHandler, 1)), kVmPtrShift);
    Inst* cur = B.ldPtr(bHandler, curP, TC_RE_BTBUF);
    Inst* minP = B.ldPtr(bHandler, B.elemPtr(bHandler, btBufSlot, B.bin(bHandler, Op::Sub, IT_W, top, B.cW(bHandler, 2)), kVmPtrShift),
                         TC_RE_BTBUF);
    Block *bBack = f->newBlock(nullptr), *bAt = f->newBlock(nullptr), *bKeep = f->newBlock(nullptr), *bPop = f->newBlock(nullptr);
    B.br(bHandler, bBack);
    Inst* qPhi = f->emitEnd(bBack, Op::Phi, IT_W);
    addArg(qPhi, cur);
    Inst* q = B.bin(bBack, Op::Sub, IT_W, qPhi, B.cW(bBack, 1));
    Inst* c = B.ld(bBack, B.bin(bBack, Op::Add, IT_W, argS, q), IT_W, TC_ANY, 1, false);
    B.condBr(bBack, B.cmp(bBack, Op::Eq, B.bin(bBack, Op::And, IT_W, c, B.cW(bBack, 0xc0)), B.cW(bBack, 0x80)), bBack, bAt);
    addArg(qPhi, q);
    stSp(bAt, q);
    B.condBr(bAt, B.cmp(bAt, Op::LtU, minP, q), bKeep, bPop, VM_PROB_LOOP);
    B.stPtr(bKeep, curP, q, TC_RE_BTBUF);
    B.stPtr(bKeep, btTopSlot, B.bin(bKeep, Op::Add, IT_W, top, B.cW(bKeep, 1)), TC_RE_BTTOP);
    B.br(bKeep, nextB);
    B.stPtr(bPop, btTopSlot, B.bin(bPop, Op::Sub, IT_W, top, B.cW(bPop, 2)), TC_RE_BTTOP);
    B.br(bPop, nextB);
    return bGoNext;
  }

  // Emit exact or ASCII-icase literal string comparison at s + sp; advances sp and returns updated block
  Block* emitMatchLitStr(Block* b, Block* failB, std::string_view lit, bool icase, bool skipFirstByte = false) {
    size_t slen = lit.size();
    if (slen == 0)
      return b;
    Inst* sp = ldSp(b);
    Inst* endSp = B.bin(b, Op::Add, IT_W, sp, B.cW(b, (i64)slen));
    Block* bCmp = f->newBlock(nullptr);
    B.condBr(b, B.cmp(b, Op::LeU, endSp, argLen), bCmp, failB, VM_PROB_LIKELY);

    Inst* base = B.bin(bCmp, Op::Add, IT_W, argS, sp);
    Block* cur = bCmp;
    size_t off = skipFirstByte ? 1 : 0;
    bool canWide = (T.features & FT_MISALIGNED) != 0 && T.wordBits() == 64;
    while (off < slen) {
      size_t rem = slen - off;
      size_t chunk = (canWide && rem >= 8) ? 8 : (canWide && rem >= 4) ? 4
                                             : (canWide && rem >= 2)   ? 2
                                                                       : 1;
      uint64_t want = 0, orMask = 0;
      for (size_t k = 0; k < chunk; k++) {
        u8 c = (u8)lit[off + k];
        u8 lo = icase ? VmReProg::toLowerAscii(c) : c;
        u8 om = (icase && VmReProg::isAsciiLetter(c)) ? 0x20u : 0u;
        size_t shift = T.bigEndian ? (chunk - 1 - k) * 8 : k * 8;
        want |= (uint64_t)lo << shift;
        orMask |= (uint64_t)om << shift;
      }
      Inst* v = B.ldOff(cur, base, (i64)off, IT_W, TC_ANY, (u8)chunk, false);
      if (orMask)
        v = B.bin(cur, Op::Or, IT_W, v, B.cW(cur, (i64)orMask));
      Block* nxt = f->newBlock(nullptr);
      B.condBr(cur, B.cmp(cur, Op::Eq, v, B.cW(cur, (i64)want)), nxt, failB);
      cur = nxt;
      off += chunk;
    }
    stSp(cur, endSp);
    return cur;
  }

  // Emit inline search for exact literal needle (2..32 bytes) using rarest-byte memchr + unaligned wide compares
  // Returns block where posSlot holds match start (or branches to notFoundB)
  Block* emitFindLitInline(Block* b, Block* notFoundB, std::string_view lit, Inst* startPos) {
    size_t nlen = lit.size();
    size_t bestOff = vmRarestLetter(lit);
    Block* bLoop = f->newBlock(nullptr);
    B.stPtr(b, posSlot, startPos, TC_RE_POS);
    B.br(b, bLoop);

    Inst* p = B.ldPtr(bLoop, posSlot, TC_RE_POS);
    Block* bSearch = f->newBlock(nullptr);
    B.condBr(bLoop, B.cmp(bLoop, Op::LeU, B.bin(bLoop, Op::Add, IT_W, p, B.cW(bLoop, (i64)nlen)), argLen), bSearch,
             notFoundB, VM_PROB_LIKELY);

    Inst* maxScan = B.bin(bSearch, Op::Sub, IT_W, B.bin(bSearch, Op::Sub, IT_W, argLen, p), B.cW(bSearch, (i64)(nlen - 1)));
    Inst* scanPtr = bestOff ? B.bin(bSearch, Op::Add, IT_W, B.bin(bSearch, Op::Add, IT_W, argS, p), B.cW(bSearch, (i64)bestOff))
                            : B.bin(bSearch, Op::Add, IT_W, argS, p);
    Inst* hitPtr = B.call(bSearch, getMemchr(), IT_W, {scanPtr, B.cW(bSearch, (i64)(u8)lit[bestOff]), maxScan});
    Block* bCheck = f->newBlock(nullptr);
    B.condBr(bSearch, B.cmp(bSearch, Op::Ne, hitPtr, B.cW(bSearch, 0)), bCheck, notFoundB);

    Inst* candPtr = bestOff ? B.bin(bCheck, Op::Sub, IT_W, hitPtr, B.cW(bCheck, (i64)bestOff)) : hitPtr;
    Inst* hitPos = B.bin(bCheck, Op::Sub, IT_W, candPtr, argS);
    Block* bFound = f->newBlock(nullptr);
    Block* bRetry = f->newBlock(nullptr);
    if (nlen == 2) {
      size_t other = bestOff == 0 ? 1 : 0;
      Inst* cOther = B.ldOff(bCheck, candPtr, (i64)other, IT_W, TC_ANY, 1, false);
      B.condBr(bCheck, B.cmp(bCheck, Op::Eq, cOther, B.cW(bCheck, (i64)(u8)lit[other])), bFound, bRetry);
    } else {
      Block* cur = bCheck;
      size_t off = (bestOff == 0) ? 1 : 0;
      bool canWide = (T.features & FT_MISALIGNED) != 0 && T.wordBits() == 64;
      while (off < nlen) {
        size_t rem = nlen - off;
        size_t chunk = (canWide && rem >= 8) ? 8 : (canWide && rem >= 4) ? 4
                                               : (canWide && rem >= 2)   ? 2
                                                                         : 1;
        uint64_t want = 0;
        for (size_t k = 0; k < chunk; k++) {
          size_t shift = T.bigEndian ? (chunk - 1 - k) * 8 : k * 8;
          want |= (uint64_t)(u8)lit[off + k] << shift;
        }
        Inst* v = B.ldOff(cur, candPtr, (i64)off, IT_W, TC_ANY, (u8)chunk, false);
        Block* nxt = (off + chunk == nlen) ? bFound : f->newBlock(nullptr);
        B.condBr(cur, B.cmp(cur, Op::Eq, v, B.cW(cur, (i64)want)), nxt, bRetry);
        cur = nxt;
        off += chunk;
      }
    }
    B.stPtr(bRetry, posSlot, B.bin(bRetry, Op::Add, IT_W, hitPos, B.cW(bRetry, 1)), TC_RE_POS);
    B.br(bRetry, bLoop);

    B.stPtr(bFound, posSlot, hitPos, TC_RE_POS);
    return bFound;
  }

  // Push helpers onto btBuf (checks overflow against kBtWords -> fallbackB)
  Block* emitBtEnsure(Block* b, u32 need) {
    Inst* top = B.ldPtr(b, btTopSlot, TC_RE_BTTOP);
    Block* bOk = f->newBlock(nullptr);
    B.condBr(b, B.cmp(b, Op::LeU, B.bin(b, Op::Add, IT_W, top, B.cW(b, (i64)need)), B.cW(b, (i64)kBtWords)), bOk,
             fallbackB, VM_PROB_LIKELY);
    return bOk;
  }

  Block* emitBtPush2(Block* b, Inst* w0, i64 tag) {
    b = emitBtEnsure(b, 2);
    Inst* top = B.ldPtr(b, btTopSlot, TC_RE_BTTOP);
    Inst* p0 = B.elemPtr(b, btBufSlot, top, kVmPtrShift);
    B.stPtr(b, p0, w0, TC_RE_BTBUF);
    B.stOffPtr(b, p0, kVmPtrSz, B.cW(b, tag), TC_RE_BTBUF);
    B.stPtr(b, btTopSlot, B.bin(b, Op::Add, IT_W, top, B.cW(b, 2)), TC_RE_BTTOP);
    return b;
  }

  Block* emitBtPush3(Block* b, Inst* w0, Inst* w1, i64 tag) {
    b = emitBtEnsure(b, 3);
    Inst* top = B.ldPtr(b, btTopSlot, TC_RE_BTTOP);
    Inst* p0 = B.elemPtr(b, btBufSlot, top, kVmPtrShift);
    B.stPtr(b, p0, w0, TC_RE_BTBUF);
    B.stOffPtr(b, p0, kVmPtrSz, w1, TC_RE_BTBUF);
    B.stOffPtr(b, p0, (i64)kVmPtrSz * 2, B.cW(b, tag), TC_RE_BTBUF);
    B.stPtr(b, btTopSlot, B.bin(b, Op::Add, IT_W, top, B.cW(b, 3)), TC_RE_BTTOP);
    return b;
  }

  Block* emitBtPushUndoGrp(Block* b, u32 g) {
    if constexpr (kVmIs64) {
      Inst* oldPair = B.ldOff(b, argGrps, (i64)g * 8, IT_W, TC_RE_GRPS, 8);
      return emitBtPush2(b, oldPair, -(i64)(g + 1));
    } else {
      Inst* oldS = B.ldOff(b, argGrps, (i64)g * 8, IT_W, TC_RE_GRPS, 4);
      Inst* oldE = B.ldOff(b, argGrps, (i64)g * 8 + 4, IT_W, TC_RE_GRPS, 4);
      return emitBtPush3(b, oldS, oldE, -(i64)(g + 1));
    }
  }

  Block* emitClearSubGroups(Block* b, uint64_t gMask) {
    if (!gMask)
      return b;
    for (u32 g = 1; g <= prog.ngroups && g <= VmReProg::kMaxGroups; g++) {
      if (!(gMask & (1ULL << g)))
        continue;
      if (needsBt) {
        Block *bDo = f->newBlock(nullptr), *bDone = f->newBlock(nullptr);
        if constexpr (kVmIs64) {
          Inst* oldPair = B.ldOff(b, argGrps, (i64)g * 8, IT_W, TC_RE_GRPS, 8);
          B.condBr(b, B.cmp(b, Op::Ne, oldPair, B.cW(b, -1)), bDo, bDone);
          bDo = emitBtPush2(bDo, oldPair, -(i64)(g + 1));
          B.stOff(bDo, argGrps, (i64)g * 8, B.cW(bDo, -1), TC_RE_GRPS, 8);
        } else {
          Inst* oldS = B.ldOff(b, argGrps, (i64)g * 8, IT_W, TC_RE_GRPS, 4);
          Inst* oldE = B.ldOff(b, argGrps, (i64)g * 8 + 4, IT_W, TC_RE_GRPS, 4);
          Inst* dirty = B.bin(b, Op::Or, IT_W, B.cmp(b, Op::Ne, oldS, B.cW(b, -1)), B.cmp(b, Op::Ne, oldE, B.cW(b, -1)));
          B.condBr(b, dirty, bDo, bDone);
          bDo = emitBtPush3(bDo, oldS, oldE, -(i64)(g + 1));
          B.stOff(bDo, argGrps, (i64)g * 8, B.cW(bDo, -1), TC_RE_GRPS, 4);
          B.stOff(bDo, argGrps, (i64)g * 8 + 4, B.cW(bDo, -1), TC_RE_GRPS, 4);
        }
        B.br(bDo, bDone);
        b = bDone;
      } else {
        if constexpr (kVmIs64) {
          B.stOff(b, argGrps, (i64)g * 8, B.cW(b, -1), TC_RE_GRPS, 8);
        } else {
          B.stOff(b, argGrps, (i64)g * 8, B.cW(b, -1), TC_RE_GRPS, 4);
          B.stOff(b, argGrps, (i64)g * 8 + 4, B.cW(b, -1), TC_RE_GRPS, 4);
        }
      }
    }
    return b;
  }

  Block* emitUndoRepState(Block* b, u32 slotIdx, Inst* newVal) {
    Inst* oldVal = B.ldOffPtr(b, repStateSlot, (i64)slotIdx * kVmPtrSz, TC_RE_STATE);
    b = emitBtPush3(b, oldVal, B.cW(b, (i64)slotIdx), 1);
    B.stOffPtr(b, repStateSlot, (i64)slotIdx * kVmPtrSz, newVal, TC_RE_STATE);
    return b;
  }

  Block* emitBudgetTick(Block* b) {
    Inst* rem = B.bin(b, Op::Sub, IT_W, B.ldPtr(b, budgetSlot, TC_RE_BUDGET), B.cW(b, 1));
    B.stPtr(b, budgetSlot, rem, TC_RE_BUDGET);
    Block* bOk = f->newBlock(nullptr);
    B.condBr(b, B.cmp(b, Op::LtS, B.cW(b, 0), rem), bOk, fallbackB, VM_PROB_LIKELY);
    return bOk;
  }

  i64 allocState(Block* handler) {
    i64 id = (i64)btCases.size() + 2;
    btCases.push_back({id, handler});
    return id;
  }

  // Check if a greedy single-byte Rep followed by optional nextSibling (or end-of-regex) is statically possessive
  bool isPossessiveFollow(const VmReNode& atom, const u32* followNodes, size_t followCount, bool tailEnd) const {
    if (followCount == 0)
      return tailEnd;
    const VmReNode& fn = prog.nodes[followNodes[0]];
    if (followCount == 1 && tailEnd && fn.kind == VmReNode::Eol && !fn.multiline)
      return true;
    uint64_t fMask[4] = {0, 0, 0, 0}, atomMask[4];
    if (prog.computeSeqFirst(followNodes, followCount, fMask)) {
      VmReProg::leafFirst(atom, atomMask);
      return VmReProg::masksDisjoint(atomMask, fMask);
    }
    return cannotFail(followNodes, followCount, tailEnd);
  }

  // Whether the rest of the expression matches anywhere, so nothing before it is tried again
  bool cannotFail(const u32* follow, size_t followN, bool tailEnd) const {
    if (!tailEnd || prog.allowFullMatch)
      return false;
    for (size_t i = 0; i < followN; i++) {
      const VmReNode* k = &prog.nodes[follow[i]];
      while (k->kind == VmReNode::Group)
        k = &prog.nodes[k->kids[0]];
      if (k->kind != VmReNode::Empty && !(k->kind == VmReNode::Rep && k->minR == 0))
        return false;
    }
    return true;
  }

  // How X? and X* or X+ are matched where X is never empty. Disjoint: the next byte tells if X or what follows can
  // match here. Tail: what follows matches always. Else the way out has to be kept for later
  enum class RepWay : u8 { Full, Disjoint, Tail };
  RepWay repWay(const VmReNode& n, const u32* follow, size_t followN, bool tailEnd) const {
    uint64_t x[4] = {}, y[4] = {};
    if (prog.nodes[n.kids[0]].canMatchEmpty)
      return RepWay::Full;
    if (followN && prog.computeFirstMaskRec(n.kids[0], x) && prog.computeSeqFirst(follow, followN, y) && VmReProg::masksDisjoint(x, y))
      return RepWay::Disjoint;
    return !n.lazy && cannotFail(follow, followN, tailEnd) ? RepWay::Tail : RepWay::Full;
  }
  static bool isLoop(const VmReNode& n, const VmReNode& atom) { return n.minR <= 1 && n.maxR == UINT32_MAX && !atom.canMatchEmpty; }

  // For the parts of an Alt: the bytes each begins with, whether that is known, and whether none after it begins so
  struct AltPart {
    uint64_t first[4] = {0, 0, 0, 0};
    bool known = false, alone = false;
  };
  std::vector<AltPart> altParts(const VmReNode& n) const {
    std::vector<AltPart> parts(n.kids.size());
    uint64_t later[4] = {0, 0, 0, 0};
    bool laterKnown = true;
    for (size_t i = parts.size(); i--;) {
      AltPart& p = parts[i];
      p.known = prog.computeFirstMaskRec(n.kids[i], p.first);
      laterKnown &= p.known;
      p.alone = laterKnown && VmReProg::masksDisjoint(p.first, later);
      for (int w = 0; w < 4; w++)
        later[w] |= p.first[w];
    }
    return parts;
  }
  bool isAltExclusive(const VmReNode& n) const {
    const auto parts = altParts(n);
    return std::all_of(parts.begin(), parts.end(), [](const AltPart& p) { return p.alone; });
  }
  bool looksDirectly(const VmReNode& n) const { return !n.hasGroup && !nodeUsesBt(n.kids[0], nullptr, 0, false); }

  // Goes to yesB if the byte at sp is one of the mask, to noB if not or at the end of the text
  void emitNextIn(Block* b, const uint64_t mask[4], Block* yesB, Block* noB) {
    Inst* sp = ldSp(b);
    Block* bIn = f->newBlock(nullptr);
    B.condBr(b, B.cmp(b, Op::LtU, sp, argLen), bIn, noB, VM_PROB_LIKELY);
    B.condBr(bIn, emitTestMask(bIn, B.ld(bIn, B.bin(bIn, Op::Add, IT_W, argS, sp), IT_W, TC_ANY, 1, false), mask), yesB, noB);
  }

  // Check if subtree can push any backtrack frame under the given continuation
  bool nodeUsesBt(u32 idx, const u32* follow, size_t followN, bool tailEnd) const {
    const VmReNode& n = prog.nodes[idx];
    switch (n.kind) {
    case VmReNode::Seq:
      for (size_t i = 0; i < n.kids.size(); i++) {
        size_t rem = n.kids.size() - 1 - i;
        if (nodeUsesBt(n.kids[i], rem ? &n.kids[i + 1] : follow, rem ? rem : followN, tailEnd && rem == 0))
          return true;
      }
      return false;
    case VmReNode::Group:
      return nodeUsesBt(n.kids[0], follow, followN, tailEnd);
    case VmReNode::Alt: {
      if (isAltExclusive(n)) {
        for (u32 k : n.kids)
          if (nodeUsesBt(k, follow, followN, tailEnd))
            return true;
        return false;
      }
      if (!(followN == 0 && tailEnd && !prog.allowFullMatch))
        return true;
      for (size_t i = 0; i + 1 < n.kids.size(); i++)
        if (prog.nodes[n.kids[i]].hasGroup || nodeUsesBt(n.kids[i], follow, followN, tailEnd))
          return true;
      return !n.kids.empty() && nodeUsesBt(n.kids.back(), follow, followN, tailEnd);
    }
    case VmReNode::Rep: {
      const VmReNode& atom = prog.nodes[n.kids[0]];
      if (atom.isSingleByte)
        return n.minR != n.maxR && (n.lazy || !isPossessiveFollow(atom, follow, followN, tailEnd));
      const bool once = n.minR == 0 && n.maxR == 1;
      if (!once && !isLoop(n, atom))
        return true;
      const RepWay way = repWay(n, follow, followN, tailEnd);
      const bool inside = once ? nodeUsesBt(n.kids[0], follow, followN, tailEnd) : nodeUsesBt(n.kids[0], nullptr, 0, false);
      return way == RepWay::Full || inside || (way == RepWay::Tail && (atom.hasGroup || n.minR));
    }
    case VmReNode::Look:
      return !looksDirectly(n);
    default:
      return false;
    }
  }

  // Pre-scan AST to determine if backtracking stack, repState, or laSlot are required
  void scanResources(u32 idx, const u32* follow, size_t followN, bool tailEnd) {
    const VmReNode& n = prog.nodes[idx];
    switch (n.kind) {
    case VmReNode::Seq:
      for (size_t i = 0; i < n.kids.size(); i++) {
        size_t rem = n.kids.size() - 1 - i;
        scanResources(n.kids[i], rem ? &n.kids[i + 1] : follow, rem ? rem : followN, tailEnd && rem == 0);
      }
      break;
    case VmReNode::Group:
      scanResources(n.kids[0], follow, followN, tailEnd);
      break;
    case VmReNode::Alt: {
      bool canLocalOnly = (followN == 0 && tailEnd && !prog.allowFullMatch);
      if (isAltExclusive(n)) {
        canLocalOnly = true;
      } else if (canLocalOnly) {
        for (size_t i = 0; i + 1 < n.kids.size(); i++)
          if (prog.nodes[n.kids[i]].hasGroup || nodeUsesBt(n.kids[i], follow, followN, tailEnd)) {
            canLocalOnly = false;
            break;
          }
      }
      if (!canLocalOnly)
        needsBt = true;
      for (u32 k : n.kids)
        scanResources(k, follow, followN, tailEnd);
      break;
    }
    case VmReNode::Rep: {
      const VmReNode& atom = prog.nodes[n.kids[0]];
      if (atom.isSingleByte) {
        if (n.minR == n.maxR)
          return;
        if (!n.lazy && isPossessiveFollow(atom, follow, followN, tailEnd))
          return;
        needsBt = true;
        return;
      }
      needsBt |= nodeUsesBt(idx, follow, followN, tailEnd);
      bool simpleOpt = (n.minR == 0 && n.maxR == 1);
      bool simpleStar = isLoop(n, atom);
      numLaSlots += simpleStar;
      if (simpleOpt && atom.canMatchEmpty) {
        usesRepState = true;
        numRepStates += 1;
      } else if (!simpleOpt && !simpleStar) {
        usesRepState = true;
        numRepStates += 2;
      }
      if (simpleOpt && !atom.canMatchEmpty)
        scanResources(n.kids[0], follow, followN, tailEnd);
      else
        scanResources(n.kids[0], nullptr, 0, false);
      break;
    }
    case VmReNode::Look:
      needsBt |= !looksDirectly(n);
      numLaSlots += 2;
      scanResources(n.kids[0], nullptr, 0, false);
      break;
    default:
      break;
    }
  }

  // Emit tight SSA loop matching a single-byte atom between minR and maxR times
  // Returns block after loop with spSlot updated; fails to failB if < minR matched
  Block* emitSingleByteRep(Block* b, Block* nextB, Block* failB, const VmReNode& r, const VmReNode& atom,
                           const u32* follow, size_t followN, bool tailEnd) {
    // 1. Match mandatory minR bytes
    if (r.minR > 0) {
      if (r.minR <= 3) {
        for (u32 k = 0; k < r.minR; k++) {
          Inst* sp = ldSp(b);
          Block *bChk = f->newBlock(nullptr), *bNxt = f->newBlock(nullptr);
          B.condBr(b, B.cmp(b, Op::LtU, sp, argLen), bChk, failB, VM_PROB_LIKELY);
          Inst* ch = B.ld(bChk, B.bin(bChk, Op::Add, IT_W, argS, sp), IT_W, TC_ANY, 1, false);
          B.condBr(bChk, emitTestMask(bChk, ch, atom.mask), bNxt, failB);
          stSp(bNxt, B.bin(bNxt, Op::Add, IT_W, sp, B.cW(bNxt, 1)));
          b = bNxt;
        }
      } else {
        Inst* sp0 = ldSp(b);
        Inst* reqEnd = B.bin(b, Op::Add, IT_W, sp0, B.cW(b, (i64)r.minR));
        Block *bPre = f->newBlock(nullptr), *bHdr = f->newBlock(nullptr), *bBody = f->newBlock(nullptr),
              *bDone = f->newBlock(nullptr);
        B.condBr(b, B.cmp(b, Op::LeU, reqEnd, argLen), bPre, failB, VM_PROB_LIKELY);
        B.br(bPre, bHdr);
        Inst* pPhi = f->emitEnd(bHdr, Op::Phi, IT_W);
        addArg(pPhi, sp0);
        B.condBr(bHdr, B.cmp(bHdr, Op::LtU, pPhi, reqEnd), bBody, bDone, VM_PROB_LOOP);
        Inst* ch = B.ld(bBody, B.bin(bBody, Op::Add, IT_W, argS, pPhi), IT_W, TC_ANY, 1, false);
        Inst* pNext = B.bin(bBody, Op::Add, IT_W, pPhi, B.cW(bBody, 1));
        B.condBr(bBody, emitTestMask(bBody, ch, atom.mask), bHdr, failB, VM_PROB_LOOP);
        addArg(pPhi, pNext);
        stSp(bDone, reqEnd);
        b = bDone;
      }
    }

    if (r.minR == r.maxR) {
      B.br(b, nextB);
      return b;
    }

    Inst* minPos = ldSp(b);
    Inst* endLim = argLen;
    if (r.maxR != UINT32_MAX) {
      u64 extra = (u64)r.maxR - (u64)r.minR;
      Inst* rem = B.bin(b, Op::Sub, IT_W, argLen, minPos);
      Inst* cap = B.sel(b, B.cmp(b, Op::LtU, rem, B.cW(b, (i64)extra)), rem, B.cW(b, (i64)extra));
      endLim = B.bin(b, Op::Add, IT_W, minPos, cap);
    }

    if (r.lazy) {
      // Lazy single-byte repeat: try 0 extra first, push ONE O(1) lazy-advance frame if minPos < endLim
      Block *bPush = f->newBlock(nullptr), *bTry = f->newBlock(nullptr), *bHandler = f->newBlock(nullptr);
      i64 stId = allocState(bHandler);
      B.condBr(b, B.cmp(b, Op::LtU, minPos, endLim), bPush, bTry);
      bPush = emitBtPush3(bPush, endLim, minPos, stId);
      B.br(bPush, bTry);
      B.br(bTry, nextB);

      // Handler: peek curSp = btBuf[btTop-1], maxPos = btBuf[btTop-2]
      Inst* top = B.ldPtr(bHandler, btTopSlot, TC_RE_BTTOP);
      Inst* curSp = B.ldPtr(bHandler, B.elemPtr(bHandler, btBufSlot, B.bin(bHandler, Op::Sub, IT_W, top, B.cW(bHandler, 1)), kVmPtrShift),
                            TC_RE_BTBUF);
      Inst* maxP = B.ldPtr(bHandler, B.elemPtr(bHandler, btBufSlot, B.bin(bHandler, Op::Sub, IT_W, top, B.cW(bHandler, 2)), kVmPtrShift),
                           TC_RE_BTBUF);
      Block *bMatch = f->newBlock(nullptr), *bNoMore = f->newBlock(nullptr);
      Inst* ch = B.ld(bHandler, B.bin(bHandler, Op::Add, IT_W, argS, curSp), IT_W, TC_ANY, 1, false);
      B.condBr(bHandler, emitTestMask(bHandler, ch, atom.mask), bMatch, bNoMore);
      B.stPtr(bNoMore, btTopSlot, B.bin(bNoMore, Op::Sub, IT_W, top, B.cW(bNoMore, 2)), TC_RE_BTTOP);
      B.br(bNoMore, btPopB);

      Inst* nxtSp = B.bin(bMatch, Op::Add, IT_W, curSp, B.cW(bMatch, 1));
      Block *bKeep = f->newBlock(nullptr), *bPop = f->newBlock(nullptr), *bGo = f->newBlock(nullptr);
      B.condBr(bMatch, B.cmp(bMatch, Op::LtU, nxtSp, maxP), bKeep, bPop);
      B.stPtr(bKeep, B.elemPtr(bKeep, btBufSlot, B.bin(bKeep, Op::Sub, IT_W, top, B.cW(bKeep, 1)), kVmPtrShift), nxtSp, TC_RE_BTBUF);
      B.stPtr(bKeep, btTopSlot, B.bin(bKeep, Op::Add, IT_W, top, B.cW(bKeep, 1)), TC_RE_BTTOP);
      B.br(bKeep, bGo);
      B.stPtr(bPop, btTopSlot, B.bin(bPop, Op::Sub, IT_W, top, B.cW(bPop, 2)), TC_RE_BTTOP);
      B.br(bPop, bGo);
      stSp(bGo, nxtSp);
      B.br(bGo, nextB);
      return bTry;
    }

    // Greedy single-byte repeat: tight forward scan loop
    Block *bHdr = f->newBlock(nullptr), *bBody = f->newBlock(nullptr), *bExit = f->newBlock(nullptr);
    B.br(b, bHdr);
    Inst* pPhi = f->emitEnd(bHdr, Op::Phi, IT_W);
    addArg(pPhi, minPos);
    B.condBr(bHdr, B.cmp(bHdr, Op::LtU, pPhi, endLim), bBody, bExit, VM_PROB_LOOP);
    Inst* ch = B.ld(bBody, B.bin(bBody, Op::Add, IT_W, argS, pPhi), IT_W, TC_ANY, 1, false);
    Inst* pNext = B.bin(bBody, Op::Add, IT_W, pPhi, B.cW(bBody, 1));
    B.condBr(bBody, emitTestMask(bBody, ch, atom.mask), bHdr, bExit, VM_PROB_LOOP);
    addArg(pPhi, pNext);

    stSp(bExit, pPhi);
    if (isPossessiveFollow(atom, follow, followN, tailEnd)) {
      B.br(bExit, nextB);
      return bExit;
    }

    // Non-possessive greedy: push ONE O(1) backward-scan frame if pPhi > minPos
    Block *bPush = f->newBlock(nullptr), *bGoNext = f->newBlock(nullptr), *bHandler = f->newBlock(nullptr);
    i64 stId = allocState(bHandler);
    B.condBr(bExit, B.cmp(bExit, Op::LtU, minPos, pPhi), bPush, bGoNext);
    bPush = emitBtPush3(bPush, minPos, B.bin(bPush, Op::Sub, IT_W, pPhi, B.cW(bPush, 1)), stId);
    B.br(bPush, bGoNext);
    B.br(bGoNext, nextB);

    // Backtrack handler: step sp backward by 1 in-place without stack growth
    Inst* top = B.ldPtr(bHandler, btTopSlot, TC_RE_BTTOP);
    Inst* curSp = B.ldPtr(bHandler, B.elemPtr(bHandler, btBufSlot, B.bin(bHandler, Op::Sub, IT_W, top, B.cW(bHandler, 1)), kVmPtrShift),
                          TC_RE_BTBUF);
    Inst* minP = B.ldPtr(bHandler, B.elemPtr(bHandler, btBufSlot, B.bin(bHandler, Op::Sub, IT_W, top, B.cW(bHandler, 2)), kVmPtrShift),
                         TC_RE_BTBUF);
    Block *bKeep = f->newBlock(nullptr), *bPop = f->newBlock(nullptr), *bResume = f->newBlock(nullptr);
    B.condBr(bHandler, B.cmp(bHandler, Op::LtU, minP, curSp), bKeep, bPop, VM_PROB_LOOP);
    B.stPtr(bKeep, B.elemPtr(bKeep, btBufSlot, B.bin(bKeep, Op::Sub, IT_W, top, B.cW(bKeep, 1)), kVmPtrShift),
            B.bin(bKeep, Op::Sub, IT_W, curSp, B.cW(bKeep, 1)), TC_RE_BTBUF);
    B.stPtr(bKeep, btTopSlot, B.bin(bKeep, Op::Add, IT_W, top, B.cW(bKeep, 1)), TC_RE_BTTOP);
    B.br(bKeep, bResume);
    B.stPtr(bPop, btTopSlot, B.bin(bPop, Op::Sub, IT_W, top, B.cW(bPop, 2)), TC_RE_BTTOP);
    B.br(bPop, bResume);
    stSp(bResume, curSp);
    B.br(bResume, nextB);
    return bGoNext;
  }

  // Compile an Alt of >= 4 literal branches using Op::Switch on the first byte
  bool tryEmitLitSwitchAlt(Block* b, Block* nextB, Block* failB, const VmReNode& alt, bool localOnly) {
    if (alt.kids.size() < 4 || alt.back)
      return false;
    struct Entry {
      std::string_view lit;
      bool icase;
    };
    std::vector<Entry> entries;
    entries.reserve(alt.kids.size());
    for (u32 k : alt.kids) {
      const VmReNode& kn = prog.nodes[k];
      if (kn.kind == VmReNode::Lit)
        entries.push_back({std::string_view((const char*)&kn.ch, 1), kn.icase});
      else if (kn.kind == VmReNode::LitStr && kn.strLen > 0)
        entries.push_back({std::string_view(prog.litPool.data() + kn.strOff, kn.strLen), kn.icase});
      else
        return false;
    }
    // Group branch indices by first byte (preserving priority order)
    std::vector<u32> buckets[256];
    for (u32 bi = 0; bi < (u32)entries.size(); bi++) {
      u8 c0 = (u8)entries[bi].lit[0];
      if (entries[bi].icase && VmReProg::isAsciiLetter(c0)) {
        u8 lo = VmReProg::toLowerAscii(c0);
        buckets[lo].push_back(bi);
        buckets[lo - 32].push_back(bi);
      } else {
        buckets[c0].push_back(bi);
      }
    }
    Inst* sp = ldSp(b);
    Block* bSw = f->newBlock(nullptr);
    B.condBr(b, B.cmp(b, Op::LtU, sp, argLen), bSw, failB, VM_PROB_LIKELY);
    Inst* ch = B.ld(bSw, B.bin(bSw, Op::Add, IT_W, argS, sp), IT_W, TC_ANY, 1, false);

    // Emit switch constants before Op::Switch terminator
    std::vector<std::pair<Inst*, Block*>> swCases;
    std::vector<std::pair<u32, Block*>> bucketBlocks;
    for (u32 c = 0; c < 256; c++) {
      if (buckets[c].empty())
        continue;
      Block* bb = f->newBlock(nullptr);
      swCases.push_back({B.cW(bSw, (i64)c), bb});
      bucketBlocks.push_back({c, bb});
    }
    Inst* sw = f->emitEnd(bSw, Op::Switch, IT_VOID, IRFunc::zeroLoc, ch);
    bSw->succs.push(failB);
    failB->preds.push(bSw);
    for (auto [kc, tgt] : swCases) {
      addArg(sw, kc);
      bSw->succs.push(tgt);
      tgt->preds.push(bSw);
    }

    for (auto [c, bb] : bucketBlocks) {
      const auto& brs = buckets[c];
      Block* curTry = bb;
      for (size_t i = 0; i < brs.size(); i++) {
        const Entry& e = entries[brs[i]];
        bool isLast = (i + 1 == brs.size());
        Block* nextTry = isLast ? failB : f->newBlock(nullptr);
        Block* matchedB = emitMatchLitStr(curTry, nextTry, e.lit, e.icase, true);
        if (!isLast && !localOnly) {
          // If continuation fails, restore pre-match sp and try next branch in bucket
          Block* btHandler = f->newBlock(nullptr);
          i64 stId = allocState(btHandler);
          Inst* savedSp = B.bin(matchedB, Op::Sub, IT_W, ldSp(matchedB), B.cW(matchedB, (i64)e.lit.size()));
          matchedB = emitBtPush2(matchedB, savedSp, stId);
          B.br(matchedB, nextB);
          Inst* top = B.ldPtr(btHandler, btTopSlot, TC_RE_BTTOP);
          Inst* ntop = B.bin(btHandler, Op::Sub, IT_W, top, B.cW(btHandler, 1));
          stSp(btHandler, B.ldPtr(btHandler, B.elemPtr(btHandler, btBufSlot, ntop, kVmPtrShift), TC_RE_BTBUF));
          B.stPtr(btHandler, btTopSlot, ntop, TC_RE_BTTOP);
          B.br(btHandler, nextTry);
        } else {
          B.br(matchedB, nextB);
        }
        curTry = nextTry;
      }
    }
    return true;
  }

  u32 curRepIdx = 0;
  u32 curLaIdx = 0;

  void emitLeafBack(Block* b, const VmReNode& n, Block* nextB, Block* failB) {
    Inst* sp = ldSp(b);
    Block* at = f->newBlock(nullptr);
    B.condBr(b, B.cmp(b, Op::Ne, sp, B.cW(b, 0)), at, failB, VM_PROB_LIKELY);
    Inst* p = nullptr;
    if (n.wide) {  // over the bytes that continue a character
      Block *bHdr = f->newBlock(nullptr), *bAt = f->newBlock(nullptr);
      B.br(at, bHdr);
      Inst* q = f->emitEnd(bHdr, Op::Phi, IT_W);
      addArg(q, sp);
      p = B.bin(bHdr, Op::Sub, IT_W, q, B.cW(bHdr, 1));
      Inst* c = B.ld(bHdr, B.bin(bHdr, Op::Add, IT_W, argS, p), IT_W, TC_ANY, 1, false);
      B.condBr(bHdr, B.cmp(bHdr, Op::Eq, B.bin(bHdr, Op::And, IT_W, c, B.cW(bHdr, 0xc0)), B.cW(bHdr, 0x80)), bHdr, bAt);
      addArg(q, p);
      emitWideStep(bAt, p, n, failB);
      at = bAt;
    } else {
      p = B.bin(at, Op::Sub, IT_W, sp, B.cW(at, 1));
      Inst* c = B.ld(at, B.bin(at, Op::Add, IT_W, argS, p), IT_W, TC_ANY, 1, false);
      Block* bOk = f->newBlock(nullptr);
      B.condBr(at, emitTestMask(at, c, n.mask), bOk, failB);
      at = bOk;
    }
    stSp(at, p);
    B.br(at, nextB);
  }

  void emitBackref(Block* b, const VmReNode& n, Block* nextB, Block* failB) {
    Inst *from = B.cW(b, 0), *to = B.cW(b, 0), *zero = B.cW(b, 0);
    for (u32 g : n.refs) {
      Inst* s = B.ldOff(b, argGrps, (i64)g * 8, IT_W, TC_RE_GRPS, 4, true);
      Inst* e = B.ldOff(b, argGrps, (i64)g * 8 + 4, IT_W, TC_RE_GRPS, 4, true);
      Inst* set = B.cmp(b, Op::LeS, zero, B.bin(b, Op::Or, IT_W, s, e));
      from = B.sel(b, set, s, from);
      to = B.sel(b, set, e, to);
    }
    Inst *len = B.bin(b, Op::Sub, IT_W, to, from), *sp = ldSp(b);
    Block *bAny = f->newBlock(nullptr), *bHdr = f->newBlock(nullptr), *bOn = f->newBlock(nullptr), *bDone = f->newBlock(nullptr);
    B.condBr(b, B.cmp(b, Op::Ne, len, zero), bAny, nextB, VM_PROB_LIKELY);
    if (n.refStep) {
      const std::string name = "__vmre_ref_" + std::to_string((uintptr_t)n.refStep);
      const u32 fn = vmRegHost(M, syms, name.c_str(), (void*)n.refStep, kVmValTy, {IT_W, IT_W, IT_W, IT_W, IT_W}, true);
      Inst* r = B.call(bAny, fn, kVmValTy, {argS, from, to, sp, argLen});
      r = kVmIs64 ? r : B.truncW(bAny, r);
      B.condBr(bAny, B.cmp(bAny, Op::LeS, B.cW(bAny, 0), r), bDone, failB);
      stSp(bDone, r);
      B.br(bDone, nextB);
      return;
    }
    Inst* end = B.bin(bAny, n.back ? Op::Sub : Op::Add, IT_W, sp, len);
    Inst *a = B.bin(bAny, Op::Add, IT_W, argS, from), *t = B.bin(bAny, Op::Add, IT_W, argS, n.back ? end : sp), *first = B.cW(bAny, 0);
    B.condBr(bAny, n.back ? B.cmp(bAny, Op::LeU, len, sp) : B.cmp(bAny, Op::LeU, end, argLen), bHdr, failB, VM_PROB_LIKELY);
    Inst* i = f->emitEnd(bHdr, Op::Phi, IT_W);
    addArg(i, first);
    Inst* same = B.cmp(bHdr, Op::Eq, B.ld(bHdr, B.bin(bHdr, Op::Add, IT_W, a, i), IT_W, TC_ANY, 1, false),
                       B.ld(bHdr, B.bin(bHdr, Op::Add, IT_W, t, i), IT_W, TC_ANY, 1, false));
    B.condBr(bHdr, same, bOn, failB);
    Inst* i1 = B.bin(bOn, Op::Add, IT_W, i, B.cW(bOn, 1));
    B.condBr(bOn, B.cmp(bOn, Op::LtU, i1, len), bHdr, bDone);
    addArg(i, i1);
    stSp(bDone, end);
    B.br(bDone, nextB);
  }

  // Takes back the last choice of a position, which is where b goes on
  void emitPopSp(Block* b) const {
    Inst* ntop = B.bin(b, Op::Sub, IT_W, B.ldPtr(b, btTopSlot, TC_RE_BTTOP), B.cW(b, 1));
    stSp(b, B.ldPtr(b, B.elemPtr(b, btBufSlot, ntop, kVmPtrShift), TC_RE_BTBUF));
    B.stPtr(b, btTopSlot, ntop, TC_RE_BTTOP);
  }

  void emitNode(Block* b, u32 idx, Block* nextB, Block* failB, const u32* follow, size_t followN, bool tailEnd) {
    const VmReNode& n = prog.nodes[idx];
    if (n.back && (n.kind == VmReNode::Lit || n.kind == VmReNode::Dot || n.kind == VmReNode::ClassMask)) {
      emitLeafBack(b, n, nextB, failB);
      return;
    }
    switch (n.kind) {
    case VmReNode::Empty:
      B.br(b, nextB);
      return;
    case VmReNode::Backref:
      emitBackref(b, n, nextB, failB);
      return;
    case VmReNode::Lit: {
      Inst* sp = ldSp(b);
      Block* bChk = f->newBlock(nullptr);
      B.condBr(b, B.cmp(b, Op::LtU, sp, argLen), bChk, failB, VM_PROB_LIKELY);
      Inst* ch = B.ld(bChk, B.bin(bChk, Op::Add, IT_W, argS, sp), IT_W, TC_ANY, 1, false);
      Inst* ok = nullptr;
      if (n.icase && VmReProg::isAsciiLetter(n.ch))
        ok = B.cmp(bChk, Op::Eq, B.bin(bChk, Op::Or, IT_W, ch, B.cW(bChk, 32)),
                   B.cW(bChk, (i64)VmReProg::toLowerAscii(n.ch)));
      else
        ok = B.cmp(bChk, Op::Eq, ch, B.cW(bChk, (i64)n.ch));
      Block* bAdv = f->newBlock(nullptr);
      B.condBr(bChk, ok, bAdv, failB);
      stSp(bAdv, B.bin(bAdv, Op::Add, IT_W, sp, B.cW(bAdv, 1)));
      B.br(bAdv, nextB);
      return;
    }
    case VmReNode::LitStr: {
      Block* done = emitMatchLitStr(b, failB, std::string_view(prog.litPool.data() + n.strOff, n.strLen), n.icase);
      B.br(done, nextB);
      return;
    }
    case VmReNode::Dot:
    case VmReNode::ClassMask: {
      Inst* sp = ldSp(b);
      Block* bChk = f->newBlock(nullptr);
      B.condBr(b, B.cmp(b, Op::LtU, sp, argLen), bChk, failB, VM_PROB_LIKELY);
      if (n.wide) {
        Inst* q = emitWideStep(bChk, sp, n, failB);
        stSp(bChk, q);
        B.br(bChk, nextB);
        return;
      }
      Inst* ch = B.ld(bChk, B.bin(bChk, Op::Add, IT_W, argS, sp), IT_W, TC_ANY, 1, false);
      Block* bAdv = f->newBlock(nullptr);
      B.condBr(bChk, emitTestMask(bChk, ch, n.mask), bAdv, failB);
      stSp(bAdv, B.bin(bAdv, Op::Add, IT_W, sp, B.cW(bAdv, 1)));
      B.br(bAdv, nextB);
      return;
    }
    case VmReNode::Bol: {
      Inst* sp = ldSp(b);
      if (!n.multiline) {
        B.condBr(b, B.cmp(b, Op::Eq, sp, B.cW(b, 0)), nextB, failB);
      } else {
        Block* bPrev = f->newBlock(nullptr);
        B.condBr(b, B.cmp(b, Op::Eq, sp, B.cW(b, 0)), nextB, bPrev);
        Inst* prevC = B.ld(bPrev, B.bin(bPrev, Op::Add, IT_W, argS, B.bin(bPrev, Op::Sub, IT_W, sp, B.cW(bPrev, 1))),
                           IT_W, TC_ANY, 1, false);
        emitLineEnd(bPrev, prevC, sp, true, nextB, failB);
      }
      return;
    }
    case VmReNode::Eol: {
      Inst* sp = ldSp(b);
      if (!n.multiline) {
        B.condBr(b, B.cmp(b, Op::Eq, sp, argLen), nextB, failB);
      } else {
        Block* bCur = f->newBlock(nullptr);
        B.condBr(b, B.cmp(b, Op::Eq, sp, argLen), nextB, bCur);
        Inst* curC = B.ld(bCur, B.bin(bCur, Op::Add, IT_W, argS, sp), IT_W, TC_ANY, 1, false);
        emitLineEnd(bCur, curC, sp, false, nextB, failB);
      }
      return;
    }
    case VmReNode::WordB: {
      uint64_t wm[4];
      VmReProg::wordMask(wm);
      Inst* sp = ldSp(b);
      Block *bL = f->newBlock(nullptr), *bL0 = f->newBlock(nullptr), *bLM = f->newBlock(nullptr);
      B.condBr(b, B.cmp(b, Op::Ne, sp, B.cW(b, 0)), bL, bL0);
      Inst* lc = B.ld(bL, B.bin(bL, Op::Add, IT_W, argS, B.bin(bL, Op::Sub, IT_W, sp, B.cW(bL, 1))), IT_W, TC_ANY, 1, false);
      Inst* lw = emitTestMask(bL, lc, wm);
      B.br(bL, bLM);
      Inst* lz = B.cW(bL0, 0);
      B.br(bL0, bLM);
      Inst* leftW = B.phi2(bLM, IT_W, lw, lz);

      Block *bR = f->newBlock(nullptr), *bR0 = f->newBlock(nullptr), *bRM = f->newBlock(nullptr);
      B.condBr(bLM, B.cmp(bLM, Op::LtU, sp, argLen), bR, bR0);
      Inst* rc = B.ld(bR, B.bin(bR, Op::Add, IT_W, argS, sp), IT_W, TC_ANY, 1, false);
      Inst* rw = emitTestMask(bR, rc, wm);
      B.br(bR, bRM);
      Inst* rz = B.cW(bR0, 0);
      B.br(bR0, bRM);
      Inst* rightW = B.phi2(bRM, IT_W, rw, rz);

      B.condBr(bRM, B.cmp(bRM, n.neg ? Op::Eq : Op::Ne, leftW, rightW), nextB, failB);
      return;
    }
    case VmReNode::Seq: {
      Block* cur = b;
      for (size_t i = 0; i < n.kids.size(); i++) {
        size_t rem = n.kids.size() - 1 - i;
        Block* stepNext = rem ? f->newBlock(nullptr) : nextB;
        emitNode(cur, n.kids[i], stepNext, failB, rem ? &n.kids[i + 1] : follow, rem ? rem : followN, tailEnd && rem == 0);
        cur = stepNext;
      }
      return;
    }
    case VmReNode::Group: {
      u32 g = n.grpIdx;
      if (g == 0 || g > prog.ngroups) {
        emitNode(b, n.kids[0], nextB, failB, follow, followN, tailEnd);
        return;
      }
      if (needsBt)
        b = emitBtPushUndoGrp(b, g);
      B.stOff(b, argGrps, (i64)g * 8 + (n.back ? 4 : 0), ldSp(b), TC_RE_GRPS, 4);
      Block* closeB = f->newBlock(nullptr);
      emitNode(b, n.kids[0], closeB, failB, follow, followN, tailEnd);
      if (needsBt && (n.refMask >> g & 1))  // is not matched yet for what its own parts try next
        closeB = emitBtPushUndoGrp(closeB, g);
      B.stOff(closeB, argGrps, (i64)g * 8 + (n.back ? 0 : 4), ldSp(closeB), TC_RE_GRPS, 4);
      B.br(closeB, nextB);
      return;
    }
    case VmReNode::Alt: {
      bool localOnly = (followN == 0 && tailEnd && !prog.allowFullMatch);
      if (localOnly) {
        for (size_t i = 0; i + 1 < n.kids.size(); i++)
          if (prog.nodes[n.kids[i]].hasGroup || nodeUsesBt(n.kids[i], follow, followN, tailEnd)) {
            localOnly = false;
            break;
          }
      }
      const std::vector<AltPart> parts = altParts(n);
      const bool exclusive = std::all_of(parts.begin(), parts.end(), [](const AltPart& p) { return p.alone; });
      if (tryEmitLitSwitchAlt(b, nextB, failB, n, localOnly || exclusive))
        return;
      localOnly &= !exclusive;
      Inst* altSp = localOnly ? ldSp(b) : nullptr;
      Block* cur = b;
      for (size_t i = 0; i < n.kids.size(); i++) {
        bool isLast = (i + 1 == n.kids.size());
        if (isLast) {
          emitNode(cur, n.kids[i], nextB, failB, follow, followN, tailEnd);
        } else if (localOnly) {
          Block* nextAltB = f->newBlock(nullptr);
          emitNode(cur, n.kids[i], nextB, nextAltB, follow, followN, tailEnd);
          stSp(nextAltB, altSp);
          cur = nextAltB;
        } else {
          Block *otherB = f->newBlock(nullptr), *handlerB = otherB;
          if (parts[i].known) {
            Block* mayB = f->newBlock(nullptr);
            emitNextIn(cur, parts[i].first, mayB, otherB);
            cur = mayB;
          }
          if (!parts[i].alone) {
            if (parts[i].known)
              handlerB = f->newBlock(nullptr);
            cur = emitBtPush2(cur, ldSp(cur), allocState(handlerB));
            emitPopSp(handlerB);
            if (handlerB != otherB)
              B.br(handlerB, otherB);
          }
          emitNode(cur, n.kids[i], nextB, failB, follow, followN, tailEnd);
          cur = otherB;
        }
      }
      return;
    }
    case VmReNode::Rep: {
      const VmReNode& atom = prog.nodes[n.kids[0]];
      if (atom.wide && !atom.back) {
        emitWideRep(b, nextB, failB, n, atom, follow, followN, tailEnd);
        return;
      }
      if (atom.isSingleByte) {
        emitSingleByteRep(b, nextB, failB, n, atom, follow, followN, tailEnd);
        return;
      }
      // Subcase 1: optional atom? / atom??
      const RepWay way = repWay(n, follow, followN, tailEnd);
      uint64_t first[4] = {0, 0, 0, 0};
      const bool known = !atom.canMatchEmpty && prog.computeFirstMaskRec(n.kids[0], first);
      if (n.minR == 0 && n.maxR == 1) {
        u32 startSlotIdx = atom.canMatchEmpty ? curRepIdx++ : 0;
        if (known && (way == RepWay::Disjoint || !n.lazy)) {
          Block* mayB = f->newBlock(nullptr);
          emitNextIn(b, first, mayB, nextB);
          b = mayB;
        }
        if (way == RepWay::Disjoint) {
          b = emitClearSubGroups(b, atom.groupMask);
          emitNode(b, n.kids[0], nextB, failB, follow, followN, tailEnd);
          return;
        }
        if (way == RepWay::Tail && !atom.hasGroup && !nodeUsesBt(n.kids[0], follow, followN, tailEnd)) {
          Block* skipB = f->newBlock(nullptr);
          Inst* sp = ldSp(b);
          emitNode(b, n.kids[0], nextB, skipB, follow, followN, tailEnd);
          stSp(skipB, sp);
          B.br(skipB, nextB);
          return;
        }
        Block* runAtomB = f->newBlock(nullptr);
        if (!n.lazy) {
          Block* skipB = f->newBlock(nullptr);
          i64 stId = allocState(skipB);
          b = emitBtPush2(b, ldSp(b), stId);
          B.br(b, runAtomB);
          Inst* top = B.ldPtr(skipB, btTopSlot, TC_RE_BTTOP);
          Inst* ntop = B.bin(skipB, Op::Sub, IT_W, top, B.cW(skipB, 1));
          stSp(skipB, B.ldPtr(skipB, B.elemPtr(skipB, btBufSlot, ntop, kVmPtrShift), TC_RE_BTBUF));
          B.stPtr(skipB, btTopSlot, ntop, TC_RE_BTTOP);
          B.br(skipB, nextB);
        } else {
          Block* tryB = f->newBlock(nullptr);
          i64 stId = allocState(tryB);
          b = emitBtPush2(b, ldSp(b), stId);
          B.br(b, nextB);
          Inst* top = B.ldPtr(tryB, btTopSlot, TC_RE_BTTOP);
          Inst* ntop = B.bin(tryB, Op::Sub, IT_W, top, B.cW(tryB, 1));
          stSp(tryB, B.ldPtr(tryB, B.elemPtr(tryB, btBufSlot, ntop, kVmPtrShift), TC_RE_BTBUF));
          B.stPtr(tryB, btTopSlot, ntop, TC_RE_BTTOP);
          B.br(tryB, runAtomB);
        }
        runAtomB = emitClearSubGroups(runAtomB, atom.groupMask);
        if (atom.canMatchEmpty) {
          runAtomB = emitUndoRepState(runAtomB, startSlotIdx, ldSp(runAtomB));
          Block* afterB = f->newBlock(nullptr);
          emitNode(runAtomB, n.kids[0], afterB, failB, nullptr, 0, false);
          Inst* stP = B.ldOffPtr(afterB, repStateSlot, (i64)startSlotIdx * kVmPtrSz, TC_RE_STATE);
          B.condBr(afterB, B.cmp(afterB, Op::Ne, ldSp(afterB), stP), nextB, failB);
        } else {
          emitNode(runAtomB, n.kids[0], nextB, failB, follow, followN, tailEnd);
        }
        return;
      }
      // Subcase 2: unbounded non-empty atom* and atom+, which begins with the atom
      if (isLoop(n, atom)) {
        Block *headB = f->newBlock(nullptr), *bodyB = f->newBlock(nullptr), *againB = headB;
        const i64 topAt = (i64)curLaIdx++ * kVmPtrSz;
        const bool tail = way == RepWay::Tail, direct = tail && !nodeUsesBt(idx, follow, followN, tailEnd);
        if (tail && !direct) {
          // Nothing within an atom that has matched is tried again
          B.stOffPtr(b, laSlot, topAt, B.ldPtr(b, btTopSlot, TC_RE_BTTOP), TC_RE_LA);
          againB = f->newBlock(nullptr);
          B.stPtr(againB, btTopSlot, B.ldOffPtr(againB, laSlot, topAt, TC_RE_LA), TC_RE_BTTOP);
          B.br(againB, headB);
        }
        B.br(b, n.minR ? bodyB : headB);
        Block *h = needsBt ? emitBudgetTick(headB) : headB, *atomFailB = failB;
        if (known && (way == RepWay::Disjoint || !n.lazy)) {
          Block* mayB = way == RepWay::Disjoint ? bodyB : f->newBlock(nullptr);
          emitNextIn(h, first, mayB, nextB);
          h = mayB;
        }
        if (direct) {
          atomFailB = f->newBlock(nullptr);
          stSp(atomFailB, ldSp(h));
          B.br(atomFailB, nextB);
          B.br(h, bodyB);
        } else if (way != RepWay::Disjoint) {
          Block* laterB = f->newBlock(nullptr);
          h = emitBtPush2(h, ldSp(h), allocState(laterB));
          B.br(h, n.lazy ? nextB : bodyB);
          emitPopSp(laterB);
          B.br(laterB, n.lazy ? bodyB : nextB);
        }
        bodyB = emitClearSubGroups(bodyB, atom.groupMask);
        emitNode(bodyB, n.kids[0], againB, atomFailB, nullptr, 0, false);
        return;
      }
      // Subcase 3: general Rep(atom, minR, maxR, lazy) with undo-trailed cnt & startPos
      u32 cntIdx = curRepIdx++;
      u32 startIdx = curRepIdx++;
      b = emitUndoRepState(b, cntIdx, B.cW(b, 0));
      Block *decHeadB = f->newBlock(nullptr), *runB = f->newBlock(nullptr), *afterB = f->newBlock(nullptr);
      B.br(b, decHeadB);

      Block* decB = emitBudgetTick(decHeadB);
      Inst* cnt = B.ldOffPtr(decB, repStateSlot, (i64)cntIdx * kVmPtrSz, TC_RE_STATE);
      Block* decOptB = f->newBlock(nullptr);
      if (n.minR > 0)
        B.condBr(decB, B.cmp(decB, Op::LtU, cnt, B.cW(decB, (i64)n.minR)), runB, decOptB);
      else
        B.br(decB, decOptB);

      Block* decChooseB = f->newBlock(nullptr);
      if (n.maxR != UINT32_MAX)
        B.condBr(decOptB, B.cmp(decOptB, Op::LtU, cnt, B.cW(decOptB, (i64)n.maxR)), decChooseB, nextB);
      else
        B.br(decOptB, decChooseB);

      if (!n.lazy) {
        Block* exitB = f->newBlock(nullptr);
        i64 stId = allocState(exitB);
        decChooseB = emitBtPush2(decChooseB, ldSp(decChooseB), stId);
        B.br(decChooseB, runB);
        Inst* top = B.ldPtr(exitB, btTopSlot, TC_RE_BTTOP);
        Inst* ntop = B.bin(exitB, Op::Sub, IT_W, top, B.cW(exitB, 1));
        stSp(exitB, B.ldPtr(exitB, B.elemPtr(exitB, btBufSlot, ntop, kVmPtrShift), TC_RE_BTBUF));
        B.stPtr(exitB, btTopSlot, ntop, TC_RE_BTTOP);
        B.br(exitB, nextB);
      } else {
        Block* moreB = f->newBlock(nullptr);
        i64 stId = allocState(moreB);
        decChooseB = emitBtPush2(decChooseB, ldSp(decChooseB), stId);
        B.br(decChooseB, nextB);
        Inst* top = B.ldPtr(moreB, btTopSlot, TC_RE_BTTOP);
        Inst* ntop = B.bin(moreB, Op::Sub, IT_W, top, B.cW(moreB, 1));
        stSp(moreB, B.ldPtr(moreB, B.elemPtr(moreB, btBufSlot, ntop, kVmPtrShift), TC_RE_BTBUF));
        B.stPtr(moreB, btTopSlot, ntop, TC_RE_BTTOP);
        B.br(moreB, runB);
      }

      Inst* curCnt = B.ldOffPtr(runB, repStateSlot, (i64)cntIdx * kVmPtrSz, TC_RE_STATE);
      runB = emitUndoRepState(runB, cntIdx, B.bin(runB, Op::Add, IT_W, curCnt, B.cW(runB, 1)));
      if (atom.canMatchEmpty)
        runB = emitUndoRepState(runB, startIdx, ldSp(runB));
      runB = emitClearSubGroups(runB, atom.groupMask);
      emitNode(runB, n.kids[0], afterB, failB, nullptr, 0, false);

      if (atom.canMatchEmpty) {
        Inst* aCnt = B.ldOffPtr(afterB, repStateSlot, (i64)cntIdx * kVmPtrSz, TC_RE_STATE);
        Inst* aSt = B.ldOffPtr(afterB, repStateSlot, (i64)startIdx * kVmPtrSz, TC_RE_STATE);
        Inst* overMin = B.cmp(afterB, Op::LtU, B.cW(afterB, (i64)n.minR), aCnt);
        Inst* emptyHit = B.bin(afterB, Op::And, IT_W, overMin, B.cmp(afterB, Op::Eq, ldSp(afterB), aSt));
        B.condBr(afterB, emptyHit, failB, decHeadB);
      } else {
        B.br(afterB, decHeadB);
      }
      return;
    }
    case VmReNode::Look: {
      u32 laIdx = curLaIdx;
      curLaIdx += 2;
      if (looksDirectly(n)) {
        Inst* sp = ldSp(b);
        Block *hitB = f->newBlock(nullptr), *missB = f->newBlock(nullptr);
        emitNode(b, n.kids[0], hitB, missB, nullptr, 0, false);
        stSp(hitB, sp);
        stSp(missB, sp);
        B.br(hitB, n.neg ? failB : nextB);
        B.br(missB, n.neg ? nextB : failB);
        return;
      }
      // What its groups were stays below the choices that are discarded
      for (u32 g = 1; g <= prog.ngroups; g++)
        if (n.groupMask & (1ULL << g))
          b = emitBtPushUndoGrp(b, g);
      Inst* savedSp = ldSp(b);
      Inst* savedTop = B.ldPtr(b, btTopSlot, TC_RE_BTTOP);
      B.stOffPtr(b, laSlot, (i64)laIdx * kVmPtrSz, savedSp, TC_RE_LA);
      B.stOffPtr(b, laSlot, (i64)(laIdx + 1) * kVmPtrSz, savedTop, TC_RE_LA);
      Block *laMatchB = f->newBlock(nullptr), *laFailB = f->newBlock(nullptr);
      i64 failId = allocState(laFailB);
      b = emitBtPush2(b, savedSp, failId);
      emitNode(b, n.kids[0], laMatchB, failB, nullptr, 0, false);

      // Inner matched: discard inner choice points, restore sp
      stSp(laMatchB, B.ldOffPtr(laMatchB, laSlot, (i64)laIdx * kVmPtrSz, TC_RE_LA));
      B.stPtr(laMatchB, btTopSlot, B.ldOffPtr(laMatchB, laSlot, (i64)(laIdx + 1) * kVmPtrSz, TC_RE_LA), TC_RE_BTTOP);
      B.br(laMatchB, n.neg ? failB : nextB);

      // Inner failed: pop savedSp and proceed
      Inst* top = B.ldPtr(laFailB, btTopSlot, TC_RE_BTTOP);
      Inst* ntop = B.bin(laFailB, Op::Sub, IT_W, top, B.cW(laFailB, 1));
      stSp(laFailB, B.ldPtr(laFailB, B.elemPtr(laFailB, btBufSlot, ntop, kVmPtrShift), TC_RE_BTBUF));
      B.stPtr(laFailB, btTopSlot, ntop, TC_RE_BTTOP);
      B.br(laFailB, n.neg ? nextB : failB);
      return;
    }
    }
  }

  void buildPureLit() {
    size_t plen = prog.prefix.size();
    Block* bRetNo = f->newBlock(nullptr);
    retConst(bRetNo, -1);

    // Check from + plen <= len
    Block* bBounds = f->newBlock(nullptr);
    B.condBr(entryB, B.cmp(entryB, Op::LeU, B.bin(entryB, Op::Add, IT_W, argFrom, B.cW(entryB, (i64)plen)), argLen),
             bBounds, bRetNo, VM_PROB_LIKELY);

    Block* bAnchored = f->newBlock(nullptr);
    Block* bSearch = f->newBlock(nullptr);
    if (prog.anchoredBol)
      B.condBr(bBounds, B.cmp(bBounds, Op::Eq, argFrom, B.cW(bBounds, 0)), bAnchored, bRetNo);
    else
      B.condBr(bBounds, B.cmp(bBounds, Op::Ne, argMode, B.cW(bBounds, 0)), bAnchored, bSearch);

    // Anchored / sticky / fullMatch check at argFrom
    Block* bAncMatch = bAnchored;
    if (prog.allowFullMatch) {
      Block* bMode2 = f->newBlock(nullptr);
      Block* bAncCmp = f->newBlock(nullptr);
      B.condBr(bAnchored, B.cmp(bAnchored, Op::Eq, argMode, B.cW(bAnchored, 2)), bMode2, bAncCmp);
      B.condBr(bMode2, B.cmp(bMode2, Op::Eq, B.bin(bMode2, Op::Add, IT_W, argFrom, B.cW(bMode2, (i64)plen)), argLen),
               bAncCmp, bRetNo);
      bAncMatch = bAncCmp;
    }
    stSp(bAncMatch, argFrom);
    Block* bAncOk = emitMatchLitStr(bAncMatch, bRetNo, prog.prefix, false);
    Inst* ancEnd = ldSp(bAncOk);
    B.stOff(bAncOk, argGrps, 0, argFrom, TC_RE_GRPS, 4);
    B.stOff(bAncOk, argGrps, 4, ancEnd, TC_RE_GRPS, 4);
    retEnd(bAncOk, ancEnd);

    if (prog.anchoredBol)
      return;

    // Unanchored search using memchr / inline compare / memmem
    Block* bFound = nullptr;
    if (plen == 1) {
      Inst* hitPtr = B.call(bSearch, getMemchr(), IT_W,
                            {B.bin(bSearch, Op::Add, IT_W, argS, argFrom), B.cW(bSearch, (i64)(u8)prog.prefix[0]),
                             B.bin(bSearch, Op::Sub, IT_W, argLen, argFrom)});
      bFound = f->newBlock(nullptr);
      B.condBr(bSearch, B.cmp(bSearch, Op::Ne, hitPtr, B.cW(bSearch, 0)), bFound, bRetNo);
      B.stPtr(bFound, posSlot, B.bin(bFound, Op::Sub, IT_W, hitPtr, argS), TC_RE_POS);
    } else if (plen <= 32) {
      bFound = emitFindLitInline(bSearch, bRetNo, prog.prefix, argFrom);
    } else {
      u32 gIdx = addRoData(prog.prefix.data(), plen, 1);
      Inst* hitPtr = B.call(bSearch, getMemmem(), IT_W,
                            {B.bin(bSearch, Op::Add, IT_W, argS, argFrom), B.bin(bSearch, Op::Sub, IT_W, argLen, argFrom),
                             globalAddr(bSearch, gIdx), B.cW(bSearch, (i64)plen)});
      bFound = f->newBlock(nullptr);
      B.condBr(bSearch, B.cmp(bSearch, Op::Ne, hitPtr, B.cW(bSearch, 0)), bFound, bRetNo);
      B.stPtr(bFound, posSlot, B.bin(bFound, Op::Sub, IT_W, hitPtr, argS), TC_RE_POS);
    }
    Inst* fPos = B.ldPtr(bFound, posSlot, TC_RE_POS);
    Inst* fEnd = B.bin(bFound, Op::Add, IT_W, fPos, B.cW(bFound, (i64)plen));
    B.stOff(bFound, argGrps, 0, fPos, TC_RE_GRPS, 4);
    B.stOff(bFound, argGrps, 4, fEnd, TC_RE_GRPS, 4);
    retEnd(bFound, fEnd);
  }

  void build() {
    f = vmAddIRFunc(M, "re_match", kVmValTy, {IT_W, IT_W, IT_W, kVmValTy, IT_W}, true);
    B.f = f;
    entryB = f->newBlock(nullptr);
    argS = B.arg(entryB, 0);
    argLen = B.arg(entryB, 1);
    argFrom = B.arg(entryB, 2);
    Inst* argModeRaw = B.arg(entryB, 3, kVmValTy);
    argMode = kVmIs64 ? argModeRaw : B.truncW(entryB, argModeRaw);
    argGrps = B.arg(entryB, 4);
    spSlot = B.slot(entryB, kVmPtrSz, kVmPtrSz);
    posSlot = B.slot(entryB, kVmPtrSz, kVmPtrSz);

    if (prog.isPureLit) {
      buildPureLit();
      return;
    }

    scanResources(prog.root, nullptr, 0, true);
    limSlot = B.slot(entryB, kVmPtrSz, kVmPtrSz);
    if (!prog.reqSub.empty())
      reqHitSlot = B.slot(entryB, kVmPtrSz, kVmPtrSz);
    if (needsBt) {
      btTopSlot = B.slot(entryB, kVmPtrSz, kVmPtrSz);
      budgetSlot = B.slot(entryB, kVmPtrSz, kVmPtrSz);
      btBufSlot = B.slot(entryB, kBtWords * kVmPtrSz, 16);
      if (usesRepState && numRepStates > 0) {
        repStateSlot = B.slot(entryB, numRepStates * kVmPtrSz, kVmPtrSz);
        for (u32 ri = 0; ri < numRepStates; ri++)
          B.stOffPtr(entryB, repStateSlot, (i64)ri * kVmPtrSz, B.cW(entryB, 0), TC_RE_STATE);
      }
    }
    if (numLaSlots > 0)
      laSlot = B.slot(entryB, numLaSlots * kVmPtrSz, kVmPtrSz);

    retNoMatchB = f->newBlock(nullptr);
    retConst(retNoMatchB, -1);
    if (needsBt) {
      fallbackB = f->newBlock(nullptr);
      retConst(fallbackB, -2);
    }

    Block* cur = entryB;
    // Fast early reject: anchoredBol with from > 0, or from + minMatchLen > len
    if (prog.anchoredBol) {
      Block* bOk = f->newBlock(nullptr);
      B.condBr(cur, B.cmp(cur, Op::Eq, argFrom, B.cW(cur, 0)), bOk, retNoMatchB);
      cur = bOk;
    }
    if (prog.minMatchLen > 0) {
      Block* bOk = f->newBlock(nullptr);
      B.condBr(cur, B.cmp(cur, Op::LeU, B.bin(cur, Op::Add, IT_W, argFrom, B.cW(cur, (i64)prog.minMatchLen)), argLen),
               bOk, retNoMatchB, VM_PROB_LIKELY);
      cur = bOk;
    } else {
      Block* bOk = f->newBlock(nullptr);
      B.condBr(cur, B.cmp(cur, Op::LeU, argFrom, argLen), bOk, retNoMatchB, VM_PROB_LIKELY);
      cur = bOk;
    }

    // Compute start limit and initial pos
    Inst* maxStart = prog.minMatchLen ? B.bin(cur, Op::Sub, IT_W, argLen, B.cW(cur, (i64)prog.minMatchLen)) : argLen;
    Inst* limit = prog.anchoredBol ? argFrom : B.sel(cur, B.cmp(cur, Op::Ne, argMode, B.cW(cur, 0)), argFrom, maxStart);
    B.stPtr(cur, limSlot, limit, TC_RE_LIM);
    B.stPtr(cur, posSlot, argFrom, TC_RE_POS);

    // Whole-string required substring pre-check
    u32 reqGlob = UINT32_MAX;
    size_t rlen = prog.reqSub.size();
    if (rlen > 0) {
      if (rlen >= 2)
        reqGlob = addRoData(prog.reqSub.data(), rlen, 1);
      Inst* rStart = prog.reqMinOff ? B.bin(cur, Op::Add, IT_W, argFrom, B.cW(cur, (i64)prog.reqMinOff)) : argFrom;
      Block* bReqOk = f->newBlock(nullptr);
      B.condBr(cur, B.cmp(cur, Op::LeU, B.bin(cur, Op::Add, IT_W, rStart, B.cW(cur, (i64)rlen)), argLen), bReqOk,
               retNoMatchB, VM_PROB_LIKELY);
      cur = bReqOk;
      Inst* rFound = nullptr;
      if (rlen == 1)
        rFound = B.call(cur, getMemchr(), IT_W,
                        {B.bin(cur, Op::Add, IT_W, argS, rStart), B.cW(cur, (i64)(u8)prog.reqSub[0]),
                         B.bin(cur, Op::Sub, IT_W, argLen, rStart)});
      else
        rFound = B.call(cur, getMemmem(), IT_W,
                        {B.bin(cur, Op::Add, IT_W, argS, rStart), B.bin(cur, Op::Sub, IT_W, argLen, rStart),
                         globalAddr(cur, reqGlob), B.cW(cur, (i64)rlen)});
      Block* bReqHit = f->newBlock(nullptr);
      B.condBr(cur, B.cmp(cur, Op::Ne, rFound, B.cW(cur, 0)), bReqHit, retNoMatchB);
      cur = bReqHit;
      Inst* hitPos = B.bin(cur, Op::Sub, IT_W, rFound, argS);
      B.stPtr(cur, reqHitSlot, hitPos, TC_RE_REQ);
      if (!prog.anchoredBol && prog.reqMaxOff != SIZE_MAX) {
        Block *bAdv = f->newBlock(nullptr), *bSkipDone = f->newBlock(nullptr);
        B.condBr(cur, B.cmp(cur, Op::Eq, argMode, B.cW(cur, 0)), bAdv, bSkipDone);
        Inst* cand = B.sel(bAdv, B.cmp(bAdv, Op::LtU, B.cW(bAdv, (i64)prog.reqMaxOff), hitPos),
                           B.bin(bAdv, Op::Sub, IT_W, hitPos, B.cW(bAdv, (i64)prog.reqMaxOff)), B.cW(bAdv, 0));
        Inst* curP = B.ldPtr(bAdv, posSlot, TC_RE_POS);
        B.stPtr(bAdv, posSlot, B.sel(bAdv, B.cmp(bAdv, Op::LtU, curP, cand), cand, curP), TC_RE_POS);
        B.br(bAdv, bSkipDone);
        cur = bSkipDone;
      }
    }

    // Outer start-position loop
    Block* outerLoopB = f->newBlock(nullptr);
    B.br(cur, outerLoopB);

    Block* bAttempt = f->newBlock(nullptr);
    Block* bSkip = outerLoopB;
    if (!prog.anchoredBol) {
      // Skip ahead when mode == 0 (unanchored search)
      bool hasAnySkip = (rlen > 0 && prog.reqMaxOff != SIZE_MAX) || !prog.prefix.empty() ||
                        prog.firstSingleByte >= 0 || prog.hasFirstMask;
      if (hasAnySkip) {
        Block* bDoSkip = f->newBlock(nullptr);
        B.condBr(outerLoopB, B.cmp(outerLoopB, Op::Eq, argMode, B.cW(outerLoopB, 0)), bDoSkip, bAttempt);
        bSkip = bDoSkip;

        // 1. Bounded reqSub skip
        if (rlen > 0 && prog.reqMaxOff != SIZE_MAX) {
          Inst* p = B.ldPtr(bSkip, posSlot, TC_RE_POS);
          Inst* rh = B.ldPtr(bSkip, reqHitSlot, TC_RE_REQ);
          Inst* pOff = prog.reqMinOff ? B.bin(bSkip, Op::Add, IT_W, p, B.cW(bSkip, (i64)prog.reqMinOff)) : p;
          Block *bRefind = f->newBlock(nullptr), *bHaveHit = f->newBlock(nullptr);
          B.condBr(bSkip, B.cmp(bSkip, Op::LtU, rh, pOff), bRefind, bHaveHit);
          Block* bRfOk = f->newBlock(nullptr);
          B.condBr(bRefind, B.cmp(bRefind, Op::LeU, B.bin(bRefind, Op::Add, IT_W, pOff, B.cW(bRefind, (i64)rlen)), argLen),
                   bRfOk, retNoMatchB, VM_PROB_LIKELY);
          Inst* rf = (rlen == 1)
                         ? B.call(bRfOk, getMemchr(), IT_W,
                                  {B.bin(bRfOk, Op::Add, IT_W, argS, pOff), B.cW(bRfOk, (i64)(u8)prog.reqSub[0]),
                                   B.bin(bRfOk, Op::Sub, IT_W, argLen, pOff)})
                         : B.call(bRfOk, getMemmem(), IT_W,
                                  {B.bin(bRfOk, Op::Add, IT_W, argS, pOff), B.bin(bRfOk, Op::Sub, IT_W, argLen, pOff),
                                   globalAddr(bRfOk, reqGlob), B.cW(bRfOk, (i64)rlen)});
          Block* bRfHit = f->newBlock(nullptr);
          B.condBr(bRfOk, B.cmp(bRfOk, Op::Ne, rf, B.cW(bRfOk, 0)), bRfHit, retNoMatchB);
          B.stPtr(bRfHit, reqHitSlot, B.bin(bRfHit, Op::Sub, IT_W, rf, argS), TC_RE_REQ);
          B.br(bRfHit, bHaveHit);

          Inst* rh2 = B.ldPtr(bHaveHit, reqHitSlot, TC_RE_REQ);
          Inst* p2 = B.ldPtr(bHaveHit, posSlot, TC_RE_POS);
          Inst* cand = B.sel(bHaveHit, B.cmp(bHaveHit, Op::LtU, B.cW(bHaveHit, (i64)prog.reqMaxOff), rh2),
                             B.bin(bHaveHit, Op::Sub, IT_W, rh2, B.cW(bHaveHit, (i64)prog.reqMaxOff)), B.cW(bHaveHit, 0));
          B.stPtr(bHaveHit, posSlot, B.sel(bHaveHit, B.cmp(bHaveHit, Op::LtU, p2, cand), cand, p2), TC_RE_POS);
          bSkip = bHaveHit;
        }

        // 2. Prefix / single-byte / firstMask skip
        if (prog.prefix.size() >= 2) {
          size_t plen = prog.prefix.size();
          Inst* p = B.ldPtr(bSkip, posSlot, TC_RE_POS);
          if (plen <= 32) {
            bSkip = emitFindLitInline(bSkip, retNoMatchB, prog.prefix, p);
          } else {
            u32 pGlob = addRoData(prog.prefix.data(), plen, 1);
            Block* bPOk = f->newBlock(nullptr);
            B.condBr(bSkip, B.cmp(bSkip, Op::LeU, B.bin(bSkip, Op::Add, IT_W, p, B.cW(bSkip, (i64)plen)), argLen),
                     bPOk, retNoMatchB, VM_PROB_LIKELY);
            Inst* pf = B.call(bPOk, getMemmem(), IT_W,
                              {B.bin(bPOk, Op::Add, IT_W, argS, p), B.bin(bPOk, Op::Sub, IT_W, argLen, p),
                               globalAddr(bPOk, pGlob), B.cW(bPOk, (i64)plen)});
            Block* bPHit = f->newBlock(nullptr);
            B.condBr(bPOk, B.cmp(bPOk, Op::Ne, pf, B.cW(bPOk, 0)), bPHit, retNoMatchB);
            B.stPtr(bPHit, posSlot, B.bin(bPHit, Op::Sub, IT_W, pf, argS), TC_RE_POS);
            bSkip = bPHit;
          }
        } else if (prog.prefix.size() == 1 || prog.firstSingleByte >= 0) {
          int chByte = (prog.prefix.size() == 1) ? (u8)prog.prefix[0] : prog.firstSingleByte;
          Inst* p = B.ldPtr(bSkip, posSlot, TC_RE_POS);
          Block* bCOk = f->newBlock(nullptr);
          B.condBr(bSkip, B.cmp(bSkip, Op::LtU, p, argLen), bCOk, retNoMatchB, VM_PROB_LIKELY);
          Inst* cf = B.call(bCOk, getMemchr(), IT_W,
                            {B.bin(bCOk, Op::Add, IT_W, argS, p), B.cW(bCOk, (i64)chByte),
                             B.bin(bCOk, Op::Sub, IT_W, argLen, p)});
          Block* bCHit = f->newBlock(nullptr);
          B.condBr(bCOk, B.cmp(bCOk, Op::Ne, cf, B.cW(bCOk, 0)), bCHit, retNoMatchB);
          B.stPtr(bCHit, posSlot, B.bin(bCHit, Op::Sub, IT_W, cf, argS), TC_RE_POS);
          bSkip = bCHit;
        } else if (prog.hasFirstMask) {
          Inst* p0 = B.ldPtr(bSkip, posSlot, TC_RE_POS);
          Inst* lim = B.ldPtr(bSkip, limSlot, TC_RE_LIM);
          Block *bHdr = f->newBlock(nullptr), *bChk = f->newBlock(nullptr), *bHit = f->newBlock(nullptr);
          B.br(bSkip, bHdr);
          Inst* pPhi = f->emitEnd(bHdr, Op::Phi, IT_W);
          addArg(pPhi, p0);
          B.condBr(bHdr, B.cmp(bHdr, Op::LeU, pPhi, lim), bChk, retNoMatchB, VM_PROB_LOOP);
          Inst* c = B.ld(bChk, B.bin(bChk, Op::Add, IT_W, argS, pPhi), IT_W, TC_ANY, 1, false);
          Inst* pNext = B.bin(bChk, Op::Add, IT_W, pPhi, B.cW(bChk, 1));
          B.condBr(bChk, emitTestMask(bChk, c, prog.firstMask), bHit, bHdr);
          addArg(pPhi, pNext);
          B.stPtr(bHit, posSlot, pPhi, TC_RE_POS);
          bSkip = bHit;
        }
        // Verify pos <= limit after skip
        Inst* pAfter = B.ldPtr(bSkip, posSlot, TC_RE_POS);
        Inst* limAfter = B.ldPtr(bSkip, limSlot, TC_RE_LIM);
        B.condBr(bSkip, B.cmp(bSkip, Op::LeU, pAfter, limAfter), bAttempt, retNoMatchB, VM_PROB_LIKELY);
      } else {
        B.br(outerLoopB, bAttempt);
      }
    } else {
      B.br(outerLoopB, bAttempt);
    }

    // A step or a skip may have led into a character
    if (prog.wide) {
      Block *bIn = f->newBlock(nullptr), *bTest = f->newBlock(nullptr), *bMove = f->newBlock(nullptr);
      Inst* p = B.ldPtr(bAttempt, posSlot, TC_RE_POS);
      B.condBr(bAttempt, B.cmp(bAttempt, Op::LtU, p, argLen), bTest, bIn, VM_PROB_LIKELY);
      Inst* c = B.ld(bTest, B.bin(bTest, Op::Add, IT_W, argS, p), IT_W, TC_ANY, 1, false);
      B.condBr(bTest, B.cmp(bTest, Op::Eq, B.bin(bTest, Op::And, IT_W, c, B.cW(bTest, 0xc0)), B.cW(bTest, 0x80)), bMove, bIn);
      Inst* p1 = B.bin(bMove, Op::Add, IT_W, p, B.cW(bMove, 1));
      B.stPtr(bMove, posSlot, p1, TC_RE_POS);
      B.condBr(bMove, B.cmp(bMove, Op::LeU, p1, B.ldPtr(bMove, limSlot, TC_RE_LIM)), outerLoopB, retNoMatchB, VM_PROB_LOOP);
      bAttempt = bIn;
    }

    // Initialize attempt state at pos
    Inst* startPos = B.ldPtr(bAttempt, posSlot, TC_RE_POS);
    stSp(bAttempt, startPos);
    for (u32 g = 1; g <= prog.ngroups; g++) {
      if constexpr (kVmIs64) {
        B.stOff(bAttempt, argGrps, (i64)g * 8, B.cW(bAttempt, -1), TC_RE_GRPS, 8);
      } else {
        B.stOff(bAttempt, argGrps, (i64)g * 8, B.cW(bAttempt, -1), TC_RE_GRPS, 4);
        B.stOff(bAttempt, argGrps, (i64)g * 8 + 4, B.cW(bAttempt, -1), TC_RE_GRPS, 4);
      }
    }
    if (needsBt) {
      B.stOffPtr(bAttempt, btBufSlot, 0, B.cW(bAttempt, 0), TC_RE_BTBUF);
      B.stPtr(bAttempt, btTopSlot, B.cW(bAttempt, 1), TC_RE_BTTOP);
      B.stPtr(bAttempt, budgetSlot, B.cW(bAttempt, kInitBudget), TC_RE_BUDGET);
    }

    // Accept & AttemptFail blocks
    acceptB = f->newBlock(nullptr);
    attemptFailB = f->newBlock(nullptr);
    btPopB = needsBt ? f->newBlock(nullptr) : attemptFailB;

    if (prog.allowFullMatch) {
      Block *bCheckFull = f->newBlock(nullptr), *bRetOk = f->newBlock(nullptr);
      B.condBr(acceptB, B.cmp(acceptB, Op::Eq, argMode, B.cW(acceptB, 2)), bCheckFull, bRetOk);
      B.condBr(bCheckFull, B.cmp(bCheckFull, Op::Eq, ldSp(bCheckFull), argLen), bRetOk, btPopB);
      Inst* endP = ldSp(bRetOk);
      B.stOff(bRetOk, argGrps, 0, B.ldPtr(bRetOk, posSlot, TC_RE_POS), TC_RE_GRPS, 4);
      B.stOff(bRetOk, argGrps, 4, endP, TC_RE_GRPS, 4);
      retEnd(bRetOk, endP);
    } else {
      Inst* endP = ldSp(acceptB);
      B.stOff(acceptB, argGrps, 0, B.ldPtr(acceptB, posSlot, TC_RE_POS), TC_RE_GRPS, 4);
      B.stOff(acceptB, argGrps, 4, endP, TC_RE_GRPS, 4);
      retEnd(acceptB, endP);
    }

    // Advance start position on attempt failure
    if (prog.anchoredBol) {
      B.br(attemptFailB, retNoMatchB);
    } else {
      Inst* curP = B.ldPtr(attemptFailB, posSlot, TC_RE_POS);
      Inst* lim = B.ldPtr(attemptFailB, limSlot, TC_RE_LIM);
      Block* bStep = f->newBlock(nullptr);
      B.condBr(attemptFailB, B.cmp(attemptFailB, Op::LtU, curP, lim), bStep, retNoMatchB, VM_PROB_LOOP);
      if (prog.anchoredMlBol) {
        Inst* at = B.bin(bStep, Op::Add, IT_W, argS, curP);
        Inst* nl = prog.jsLines ? B.call(bStep, getNextLineEnd(), IT_W, {at, B.bin(bStep, Op::Add, IT_W, argS, argLen)})
                                : B.call(bStep, getMemchr(), IT_W,
                                         {at, B.cW(bStep, '\n'), B.bin(bStep, Op::Sub, IT_W, argLen, curP)});
        Block* bNlHit = f->newBlock(nullptr);
        B.condBr(bStep, B.cmp(bStep, Op::Ne, nl, B.cW(bStep, 0)), bNlHit, retNoMatchB);
        Inst* nxtP = B.bin(bNlHit, Op::Add, IT_W, B.bin(bNlHit, Op::Sub, IT_W, nl, argS), B.cW(bNlHit, 1));
        B.stPtr(bNlHit, posSlot, nxtP, TC_RE_POS);
        B.condBr(bNlHit, B.cmp(bNlHit, Op::LeU, nxtP, lim), outerLoopB, retNoMatchB, VM_PROB_LOOP);
      } else {
        B.stPtr(bStep, posSlot, B.bin(bStep, Op::Add, IT_W, curP, B.cW(bStep, 1)), TC_RE_POS);
        B.br(bStep, outerLoopB);
      }
    }

    // Emit regex AST body
    emitNode(bAttempt, prog.root, acceptB, btPopB, nullptr, 0, true);

    // Emit btPop dispatcher if needed
    if (needsBt) {
      Block* bPop = emitBudgetTick(btPopB);
      Inst* top = B.ldPtr(bPop, btTopSlot, TC_RE_BTTOP);
      Inst* ntop = B.bin(bPop, Op::Sub, IT_W, top, B.cW(bPop, 1));
      B.stPtr(bPop, btTopSlot, ntop, TC_RE_BTTOP);
      Inst* tag = B.ldPtr(bPop, B.elemPtr(bPop, btBufSlot, ntop, kVmPtrShift), TC_RE_BTBUF);

      Block* bNonEmpty = f->newBlock(nullptr);
      B.condBr(bPop, B.cmp(bPop, Op::Eq, tag, B.cW(bPop, 0)), attemptFailB, bNonEmpty);

      Block* bAfterGrp = bNonEmpty;
      if (prog.ngroups > 0) {
        Block* bUndoGrp = f->newBlock(nullptr);
        bAfterGrp = f->newBlock(nullptr);
        B.condBr(bNonEmpty, B.cmp(bNonEmpty, Op::LtS, tag, B.cW(bNonEmpty, 0)), bUndoGrp, bAfterGrp);
        Inst* gIdx = B.bin(bUndoGrp, Op::Sub, IT_W, B.un(bUndoGrp, Op::Neg, IT_W, tag), B.cW(bUndoGrp, 1));
        if constexpr (kVmIs64) {
          Inst* gTop = B.bin(bUndoGrp, Op::Sub, IT_W, ntop, B.cW(bUndoGrp, 1));
          B.stPtr(bUndoGrp, btTopSlot, gTop, TC_RE_BTTOP);
          Inst* oldPair = B.ldPtr(bUndoGrp, B.elemPtr(bUndoGrp, btBufSlot, gTop, kVmPtrShift), TC_RE_BTBUF);
          B.st(bUndoGrp, B.elemPtr(bUndoGrp, argGrps, gIdx, 3), oldPair, TC_RE_GRPS, 8);
        } else {
          Inst* gTop1 = B.bin(bUndoGrp, Op::Sub, IT_W, ntop, B.cW(bUndoGrp, 1));
          Inst* gTop2 = B.bin(bUndoGrp, Op::Sub, IT_W, ntop, B.cW(bUndoGrp, 2));
          B.stPtr(bUndoGrp, btTopSlot, gTop2, TC_RE_BTTOP);
          Inst* oldE = B.ldPtr(bUndoGrp, B.elemPtr(bUndoGrp, btBufSlot, gTop1, kVmPtrShift), TC_RE_BTBUF);
          Inst* oldS = B.ldPtr(bUndoGrp, B.elemPtr(bUndoGrp, btBufSlot, gTop2, kVmPtrShift), TC_RE_BTBUF);
          Inst* gp = B.elemPtr(bUndoGrp, argGrps, gIdx, 3);
          B.st(bUndoGrp, gp, oldS, TC_RE_GRPS, 4);
          B.stOff(bUndoGrp, gp, 4, oldE, TC_RE_GRPS, 4);
        }
        B.br(bUndoGrp, btPopB);
      }

      Block* bDispatch = bAfterGrp;
      if (usesRepState) {
        Block* bUndoState = f->newBlock(nullptr);
        bDispatch = f->newBlock(nullptr);
        B.condBr(bAfterGrp, B.cmp(bAfterGrp, Op::Eq, tag, B.cW(bAfterGrp, 1)), bUndoState, bDispatch);
        Inst* sTop1 = B.bin(bUndoState, Op::Sub, IT_W, ntop, B.cW(bUndoState, 1));
        Inst* sTop2 = B.bin(bUndoState, Op::Sub, IT_W, ntop, B.cW(bUndoState, 2));
        B.stPtr(bUndoState, btTopSlot, sTop2, TC_RE_BTTOP);
        Inst* sIdx = B.ldPtr(bUndoState, B.elemPtr(bUndoState, btBufSlot, sTop1, kVmPtrShift), TC_RE_BTBUF);
        Inst* oldV = B.ldPtr(bUndoState, B.elemPtr(bUndoState, btBufSlot, sTop2, kVmPtrShift), TC_RE_BTBUF);
        B.stPtr(bUndoState, B.elemPtr(bUndoState, repStateSlot, sIdx, kVmPtrShift), oldV, TC_RE_STATE);
        B.br(bUndoState, btPopB);
      }

      if (btCases.empty()) {
        B.br(bDispatch, attemptFailB);
      } else if (btCases.size() == 1) {
        B.br(bDispatch, btCases[0].second);
      } else {
        std::vector<Inst*> caseConsts;
        caseConsts.reserve(btCases.size());
        for (auto [id, tgt] : btCases)
          caseConsts.push_back(B.cW(bDispatch, id));
        Inst* sw = f->emitEnd(bDispatch, Op::Switch, IT_VOID, IRFunc::zeroLoc, tag);
        bDispatch->succs.push(attemptFailB);
        attemptFailB->preds.push(bDispatch);
        for (size_t i = 0; i < btCases.size(); i++) {
          addArg(sw, caseConsts[i]);
          bDispatch->succs.push(btCases[i].second);
          btCases[i].second->preds.push(bDispatch);
        }
      }
    }
  }
};

inline VmReJitFn vmReCompileJit(const VmReProg& prog, bool verifyIr = false) {
  if (!prog.supported)
    return nullptr;
  auto& pool = vmReJitPool();
  static thread_local const std::unique_ptr<Target> target = vmMakeHostTarget(false);
  Target* T = target.get();
  if (!T)
    return nullptr;
  JitCompileGuard guard;
  IRModule M;
  vmInitModule(M, *T);
  Vec<JitSym> syms;
  VmReJitBuilder builder(prog, M, *T, syms);
  builder.build();

  CompileOptions opt;
  opt.optLevel = (builder.f->blocks.n > 140u) ? 1u : 2u;
  opt.optSize = 0;
  opt.jitFast = (opt.optLevel >= 2u);
  opt.noLoopVec = true;
  opt.noSlp = true;
  opt.unroll = 0;
  opt.strictAlias = 1;
  opt.contract = false;
  opt.verifyIr = verifyIr;

  auto img = std::make_unique<JitImage>();
  Obj obj;
  StrBuf err;
  if (!jitCompileIR(M, *T, opt, *img, obj, &err, &syms, nullptr, &pool.cache))
    return nullptr;
  void* ptr = img->lookup(obj, "re_match");
  if (!ptr)
    return nullptr;
  if (img->fromCache) {
    img->detachCache();
  } else {
    std::lock_guard<std::mutex> lk(pool.mu);
    pool.fallbackImgs.push_back(std::move(img));
  }
  return (VmReJitFn)ptr;
}

inline int64_t vmReJitExec(const VmReProg& prog, const char* s, size_t len, size_t from, int64_t mode,
                           int32_t* grps, u32 ngrps, bool verifyIr = false) {
  if (!prog.supported || ngrps < prog.ngroups + 1)
    return -2;
  VmReJitFn fn = prog.jitFn;
  if (!fn) {
    if (prog.jitTried)
      return -2;
    u32 thresh = verifyIr ? 1u : VmReProg::kJitThreshold;
    if (++prog.execCount < thresh)
      return -2;
    prog.jitTried = true;
    fn = vmReCompileJit(prog, verifyIr);
    prog.jitFn = fn;
    if (!fn)
      return -2;
  }
  return fn(s, len, from, mode, grps);
}
