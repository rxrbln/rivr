// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// only: x86-64 x32 i386
// codegen: x86-64 - find vmachx frame<=0 ops<=20
// codegen: x86-64 - rounds vmachx frame<=0
// SSE4.2's string comparisons against a model of the manual's definition (Intel SDM, volume 2,
// 4.1) and SHA's instructions by known digests, where the CPU that runs the test has them
#include "rt.h"

#ifdef __SSE2__
#include <immintrin.h>

typedef union {
  unsigned char b[16];
  signed char sb[16];
  unsigned short h[8];
  short sh[8];
  unsigned w[4];
  __m128i x;
} V;

static unsigned long long seed = 88172645463325252ull;
static int fails;

static unsigned rnd(void) {
  seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17;
  return (unsigned)(seed >> 16);
}

static int element(const V* v, int i, int mode) { return mode & 1 ? mode & 2 ? v->sh[i] : v->h[i] : mode & 2 ? v->sb[i] : v->b[i]; }

static int length(const V* v, int mode) {
  int i, n = mode & 1 ? 8 : 16;
  for (i = 0; i < n && element(v, i, mode); i++)
    ;
  return i;
}

// the result bits of a, of la elements, and b, of lb
static unsigned model(const V* a, int la, const V* b, int lb, int mode) {
  int i, j, n = mode & 1 ? 8 : 16;
  unsigned r = 0, valid = 0;
  for (j = 0; j < n; j++) {
    int hit = 0, y = element(b, j, mode);
    valid |= (unsigned)(j < lb) << j;
    switch (mode >> 2 & 3) {
    case 0:
      for (i = 0; i < la; i++)
        hit |= j < lb && element(a, i, mode) == y;
      break;
    case 1:
      for (i = 0; i + 1 < la; i += 2)
        hit |= j < lb && y >= element(a, i, mode) && y <= element(a, i + 1, mode);
      break;
    case 2: hit = j < la && j < lb ? element(a, j, mode) == y : j >= la && j >= lb; break;
    case 3:
      hit = 1;
      for (i = 0; i < la && i + j < n; i++)
        hit &= i + j < lb && element(a, i, mode) == element(b, i + j, mode);
      break;
    }
    r |= (unsigned)hit << j;
  }
  return mode & 0x10 ? r ^ (mode & 0x20 ? valid : (1u << n) - 1) : r;
}

static void check(int line, const V* a, int la, const V* b, int lb, int mode, int index, __m128i mask, int c, int o, int z, int s, int above) {
  int i, n = mode & 1 ? 8 : 16, want = n;
  unsigned r = model(a, la, b, lb, mode);
  V m, e = {{0}};
  m.x = mask;
  for (i = 0; i < n; i++)
    if (r >> i & 1 && (want == n || mode & 0x40))
      want = i;
  if (mode & 0x40)
    for (i = 0; i < 16; i++)
      e.b[i] = r >> (mode & 1 ? i / 2 : i) & 1 ? 255 : 0;
  else
    e.w[0] = r;
  for (i = 0; i < 4; i++)
    want |= m.w[i] != e.w[i] ? 256 : 0;
  if (index != want || c != (r != 0) || o != (int)(r & 1) || z != (lb < n) || s != (la < n) || above != (!r && lb == n))
    puti(line), puti(mode), fails++;
}

#define ALL(M)                                                                                                          \
  check(__LINE__, &a, length(&a, M), &b, length(&b, M), M, _mm_cmpistri(a.x, b.x, M), _mm_cmpistrm(a.x, b.x, M),         \
        _mm_cmpistrc(a.x, b.x, M), _mm_cmpistro(a.x, b.x, M), _mm_cmpistrz(a.x, b.x, M), _mm_cmpistrs(a.x, b.x, M),     \
        _mm_cmpistra(a.x, b.x, M));                                                                                    \
  check(__LINE__, &a, clip(la, M), &b, clip(lb, M), M, _mm_cmpestri(a.x, la, b.x, lb, M), _mm_cmpestrm(a.x, la, b.x, lb, M), \
        _mm_cmpestrc(a.x, la, b.x, lb, M), _mm_cmpestro(a.x, la, b.x, lb, M), _mm_cmpestrz(a.x, la, b.x, lb, M),       \
        _mm_cmpestrs(a.x, la, b.x, lb, M), _mm_cmpestra(a.x, la, b.x, lb, M))

static int clip(int n, int mode) {
  n = n < 0 ? -n : n;
  return n < (mode & 1 ? 8 : 16) ? n : mode & 1 ? 8 : 16;
}

static void strings(void) {
  int i, k;
  for (k = 0; k < 40; k++) {
    V a, b;
    int la = (int)(rnd() % 40) - 20, lb = (int)(rnd() % 40) - 20;
    for (i = 0; i < 4; i++)
      a.w[i] = rnd() & 0x83038303, b.w[i] = rnd() & (k & 1 ? 0x83038303 : 0x03030303) | (k & 2 ? 0x01010101 : 0);
    ALL(_SIDD_UBYTE_OPS | _SIDD_CMP_EQUAL_ANY);
    ALL(_SIDD_UWORD_OPS | _SIDD_CMP_EQUAL_ANY | _SIDD_UNIT_MASK | _SIDD_NEGATIVE_POLARITY);
    ALL(_SIDD_SBYTE_OPS | _SIDD_CMP_RANGES | _SIDD_MOST_SIGNIFICANT);
    ALL(_SIDD_UBYTE_OPS | _SIDD_CMP_RANGES | _SIDD_MASKED_NEGATIVE_POLARITY);
    ALL(_SIDD_SWORD_OPS | _SIDD_CMP_RANGES);
    ALL(_SIDD_UBYTE_OPS | _SIDD_CMP_EQUAL_EACH | _SIDD_NEGATIVE_POLARITY);
    ALL(_SIDD_UWORD_OPS | _SIDD_CMP_EQUAL_EACH | _SIDD_MASKED_NEGATIVE_POLARITY | _SIDD_MOST_SIGNIFICANT);
    ALL(_SIDD_UBYTE_OPS | _SIDD_CMP_EQUAL_ORDERED);
    ALL(_SIDD_UWORD_OPS | _SIDD_CMP_EQUAL_ORDERED | _SIDD_MASKED_POSITIVE_POLARITY);
  }
}

// one instruction gives the index and whether there is one
__attribute__((noinline)) int find(const char* p, __m128i set) {
  for (;; p += 16) {
    __m128i v = _mm_loadu_si128((const __m128i*)p);
    int i = _mm_cmpistri(set, v, _SIDD_CMP_EQUAL_ANY);
    if (_mm_cmpistrc(set, v, _SIDD_CMP_EQUAL_ANY))
      return i;
    if (_mm_cmpistrz(set, v, _SIDD_CMP_EQUAL_ANY))
      return -1;
  }
}

static const unsigned K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

// SHA-256 of one block, the state as abef and cdgh
__attribute__((noinline)) void rounds(__m128i* s, const __m128i* block) {
  __m128i a = s[0], c = s[1], m[4];
  int i;
  for (i = 0; i < 16; i++) {
    __m128i w, k;
    if (i < 4)
      w = block[i];
    else
      w = _mm_sha256msg2_epu32(_mm_add_epi32(_mm_sha256msg1_epu32(m[i & 3], m[i + 1 & 3]), _mm_or_si128(_mm_srli_si128(m[i + 2 & 3], 4), _mm_slli_si128(m[i + 3 & 3], 12))), m[i + 3 & 3]);
    m[i & 3] = w;
    k = _mm_add_epi32(w, _mm_loadu_si128((const __m128i*)&K[4 * i]));
    c = _mm_sha256rnds2_epu32(c, a, k);
    a = _mm_sha256rnds2_epu32(a, c, _mm_shuffle_epi32(k, 0x0e));
  }
  s[0] = _mm_add_epi32(s[0], a), s[1] = _mm_add_epi32(s[1], c);
}

static __m128i sha1rounds(__m128i s, __m128i e, int i) {
  return i < 5 ? _mm_sha1rnds4_epu32(s, e, 0) : i < 10 ? _mm_sha1rnds4_epu32(s, e, 1)
                                            : i < 15   ? _mm_sha1rnds4_epu32(s, e, 2)
                                                       : _mm_sha1rnds4_epu32(s, e, 3);
}

static void sha(void) {
  // "abc" padded to a block
  V block[4] = {{{0}}}, s[2], h;
  __m128i m[4], state, save, e, e0;
  int i;
  block[0].w[0] = 0x61626380, block[3].w[3] = 24;
  s[0].x = _mm_set_epi32(0x6a09e667, 0xbb67ae85, 0x510e527f, 0x9b05688c);
  s[1].x = _mm_set_epi32(0x3c6ef372, 0xa54ff53a, 0x1f83d9ab, 0x5be0cd19);
  rounds(&s[0].x, &block[0].x);
  if (s[0].w[3] != 0xba7816bf || s[0].w[2] != 0x8f01cfea || s[1].w[3] != 0x414140de || s[1].w[2] != 0x5dae2223 ||
      s[0].w[1] != 0xb00361a3 || s[0].w[0] != 0x96177a9c || s[1].w[1] != 0xb410ff61 || s[1].w[0] != 0xf20015ad)
    puti(__LINE__), fails++;
  // SHA-1: the words from the highest lane down
  state = save = _mm_set_epi32(0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476);
  e = e0 = _mm_set_epi32(0xc3d2e1f0, 0, 0, 0);
  for (i = 0; i < 20; i++) {
    __m128i w, last = state;
    if (i < 4)
      w = _mm_shuffle_epi32(block[i].x, 0x1b);
    else
      w = _mm_sha1msg2_epu32(_mm_xor_si128(_mm_sha1msg1_epu32(m[i & 3], m[i + 1 & 3]), m[i + 2 & 3]), m[i + 3 & 3]);
    m[i & 3] = w;
    state = sha1rounds(state, i ? _mm_sha1nexte_epu32(e, w) : _mm_add_epi32(e, w), i);
    e = last;
  }
  h.x = _mm_add_epi32(state, save);
  s[0].x = _mm_sha1nexte_epu32(e, e0);
  if (h.w[3] != 0xa9993e36 || h.w[2] != 0x4706816a || h.w[1] != 0xba3e2571 || h.w[0] != 0x7850c26c || s[0].w[3] != 0x9cd0d89d)
    puti(__LINE__), fails++;
}

static unsigned cpuid(unsigned leaf, int reg) {
  unsigned r[4];
  __asm__ __volatile__("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "0"(leaf), "2"(0));
  return r[reg];
}
#endif

int main(void) {
#ifdef __SSE2__
  if (cpuid(1, 2) >> 20 & 1) {
    strings();
    if (find("no such character in here, but: one", _mm_setr_epi8(':', '!', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)) != 14 ||
        find("none in these 16 and more, really", _mm_setr_epi8('!', '?', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)) != -1)
      puti(__LINE__), fails++;
  }
  if (cpuid(0, 0) >= 7 && cpuid(7, 1) >> 29 & 1 && cpuid(1, 2) >> 9 & 1)
    sha();
  puti(fails);
#else
  puti(0);
#endif
  return 0;
}
