// rivr - SHA-256 benchmark: tests/lib/sha256.rv as an object against the
// same algorithm in C and OpenSSL; checks that all digests agree first
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <openssl/evp.h>

// rivr
void sha256_init(uint32_t* h);
void sha256_blocks(uint32_t* h, const uint8_t* p, ptrdiff_t n);
void sha256(const uint8_t* p, ptrdiff_t n, uint8_t* out);

// FIPS 180-4 reference in portable C
static const uint32_t K[64] = {
  0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
  0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
  0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
  0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
  0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
  0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
  0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
  0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

static uint32_t ror(uint32_t x, int n) { return x >> n | x << (32 - n); }

static void c_blocks(uint32_t* h, const uint8_t* p, ptrdiff_t n) {
  for (; n > 0; n--, p += 64) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
      w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
      uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ w[i - 15] >> 3;
      uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ w[i - 2] >> 10;
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
      uint32_t t1 = hh + (ror(e, 6) ^ ror(e, 11) ^ ror(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
      uint32_t t2 = (ror(a, 2) ^ ror(a, 13) ^ ror(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
      hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
  }
}

typedef void (*BlocksFn)(uint32_t*, const uint8_t*, ptrdiff_t);

// one-shot hash over a blocks function, padding as in FIPS 180-4 5.1.1
static void hashWith(BlocksFn fn, const uint8_t* p, size_t n, uint8_t* out) {
  uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  size_t full = n / 64, r = n % 64, len = r < 56 ? 64 : 128;
  uint8_t tail[128] = {0};
  fn(h, p, (ptrdiff_t)full);
  memcpy(tail, p + full * 64, r);
  tail[r] = 0x80;
  for (int i = 0; i < 8; i++) tail[len - 1 - i] = (uint8_t)((uint64_t)n * 8 >> (i * 8));
  fn(h, tail, (ptrdiff_t)(len / 64));
  for (int i = 0; i < 32; i++) out[i] = (uint8_t)(h[i / 4] >> (24 - i % 4 * 8));
}

static void rivrHash(const uint8_t* p, size_t n, uint8_t* out) { sha256(p, (ptrdiff_t)n, out); }
static void rivrBlocksHash(const uint8_t* p, size_t n, uint8_t* out) { hashWith(sha256_blocks, p, n, out); }
static void cHash(const uint8_t* p, size_t n, uint8_t* out) { hashWith(c_blocks, p, n, out); }
static void sslHash(const uint8_t* p, size_t n, uint8_t* out) {
  unsigned len;
  if (!EVP_Digest(p, n, out, &len, EVP_sha256(), NULL)) { fprintf(stderr, "EVP_Digest failed\n"); exit(2); }
}

typedef void (*HashFn)(const uint8_t*, size_t, uint8_t*);
static const struct { const char* name; HashFn fn; } impls[] = {
  {"rivr", rivrHash}, {"rivr blocks", rivrBlocksHash}, {"C cc", cHash}, {"OpenSSL", sslHash},
};
enum { NIMPL = sizeof impls / sizeof impls[0] };

static double now(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec + t.tv_nsec * 1e-9;
}

int main(int argc, char** argv) {
  size_t size = (argc > 1 ? strtoull(argv[1], NULL, 0) : 64) << 20;
  int reps = argc > 2 ? atoi(argv[2]) : 5;
  uint8_t* buf = (uint8_t*)malloc(size);
  if (!buf) { perror("malloc"); return 2; }
  uint64_t x = 0x9e3779b97f4a7c15ull;
  for (size_t i = 0; i < size; i++) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; buf[i] = (uint8_t)x; }

  // every length up to 1 KiB at varying offsets, then the whole buffer
  int bad = 0;
  for (size_t n = 0; n <= 1024 + 1 && !bad; n++) {
    size_t len = n <= 1024 ? n : size;
    const uint8_t* p = n <= 1024 ? buf + n * 37 % 4096 : buf;
    uint8_t want[32], got[32];
    sslHash(p, len, want);
    for (int k = 0; k < NIMPL; k++) {
      impls[k].fn(p, len, got);
      if (memcmp(want, got, 32)) { fprintf(stderr, "%s: wrong digest for %zu bytes\n", impls[k].name, len); bad = 1; }
    }
  }
  if (bad) return 1;
  printf("digests agree for 0..1024 bytes and %zu MiB\n", size >> 20);

  double best[NIMPL];
  for (int k = 0; k < NIMPL; k++) {
    uint8_t d[32];
    best[k] = 1e30;
    for (int r = 0; r < reps; r++) {
      double t = now();
      impls[k].fn(buf, size, d);
      t = now() - t;
      if (t < best[k]) best[k] = t;
    }
  }
  printf("%-12s %10s %10s %8s\n", "impl", "MB/s", "ns/block", "vs C");
  for (int k = 0; k < NIMPL; k++)
    printf("%-12s %10.1f %10.1f %7.2fx\n", impls[k].name, size / best[k] * 1e-6, best[k] * 1e9 / (size / 64.0), best[2] / best[k]);
  free(buf);
  return 0;
}
