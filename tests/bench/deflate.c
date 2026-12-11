// rivr - CRC-32 and raw DEFLATE (RFC 1951) benchmark: lib/std/deflate.rv as
// an object against portable C slicing-by-8 CRC-32 ($CC -O2) and system zlib;
// verifies exact CRC-32 values and cross-implementation round-trip before
// timing; argv[1] CRC MiB (64), argv[2] DEFLATE MiB (4), argv[3] passes
// (BENCH_RUNS, 3), argv[4] corpus file (tests/tools/sh.rv)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zlib.h>

#ifndef BENCH_RUNS
#define BENCH_RUNS 3
#endif

// rivr (tests/bench/deflatek.rv -> lib/std/deflate.rv)
uint32_t rv_crc32(const uint8_t* p, ptrdiff_t n);
ptrdiff_t rv_deflate(const uint8_t* src, ptrdiff_t src_len, uint8_t* dst, ptrdiff_t dst_cap);
ptrdiff_t rv_inflate(const uint8_t* src, ptrdiff_t src_len, uint8_t* dst, ptrdiff_t dst_cap);

static double now(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec + t.tv_nsec * 1e-9;
}

// portable C slicing-by-8 IEEE CRC-32 (same algorithm as lib/std/deflate.rv)
static uint32_t c_crc_tab[8][256];
static int c_crc_ready;

static void c_crc_init(void) {
  if (c_crc_ready)
    return;
  c_crc_ready = 1;
  for (uint32_t n = 0; n < 256; n++) {
    uint32_t c = n;
    for (int k = 0; k < 8; k++)
      c = (c & 1) ? (0xedb88320u ^ (c >> 1)) : (c >> 1);
    c_crc_tab[0][n] = c;
  }
  for (int s = 1; s < 8; s++)
    for (int n = 0; n < 256; n++) {
      uint32_t c = c_crc_tab[s - 1][n];
      c_crc_tab[s][n] = (c >> 8) ^ c_crc_tab[0][c & 0xff];
    }
}

static uint32_t load_le32(const uint8_t* p) {
  uint32_t v;
  memcpy(&v, p, sizeof v);
  return v;
}

static uint32_t c_crc32(const uint8_t* p, ptrdiff_t n) {
  c_crc_init();
  uint32_t c = ~0u;
  ptrdiff_t i = 0;
  for (; i + 8 <= n; i += 8) {
    uint32_t a = c ^ load_le32(p + i);
    uint32_t b = load_le32(p + i + 4);
    c = c_crc_tab[7][a & 0xff] ^ c_crc_tab[6][(a >> 8) & 0xff] ^ c_crc_tab[5][(a >> 16) & 0xff] ^
        c_crc_tab[4][a >> 24] ^ c_crc_tab[3][b & 0xff] ^ c_crc_tab[2][(b >> 8) & 0xff] ^
        c_crc_tab[1][(b >> 16) & 0xff] ^ c_crc_tab[0][b >> 24];
  }
  for (; i < n; i++)
    c = c_crc_tab[0][(c ^ p[i]) & 0xff] ^ (c >> 8);
  return ~c;
}

static uint32_t zlib_crc32(const uint8_t* p, ptrdiff_t n) {
  uLong c = crc32(0L, Z_NULL, 0);
  size_t off = 0, total = (size_t)n;
  while (off < total) {
    uInt chunk = (total - off > 0x40000000u) ? 0x40000000u : (uInt)(total - off);
    c = crc32(c, p + off, chunk);
    off += chunk;
  }
  return (uint32_t)c;
}

static ptrdiff_t zlib_deflate(const uint8_t* src, ptrdiff_t src_len, uint8_t* dst, ptrdiff_t dst_cap) {
  z_stream s;
  memset(&s, 0, sizeof s);
  if (deflateInit2(&s, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK)
    return -1;
  s.next_in = (Bytef*)src;
  s.avail_in = (uInt)src_len;
  s.next_out = dst;
  s.avail_out = (uInt)dst_cap;
  int rc = deflate(&s, Z_FINISH);
  ptrdiff_t out_len = (rc == Z_STREAM_END) ? (ptrdiff_t)s.total_out : -1;
  deflateEnd(&s);
  return out_len;
}

static ptrdiff_t zlib_inflate(const uint8_t* src, ptrdiff_t src_len, uint8_t* dst, ptrdiff_t dst_cap) {
  z_stream s;
  memset(&s, 0, sizeof s);
  if (inflateInit2(&s, -15) != Z_OK)
    return -1;
  s.next_in = (Bytef*)src;
  s.avail_in = (uInt)src_len;
  s.next_out = dst;
  s.avail_out = (uInt)dst_cap;
  int rc = inflate(&s, Z_FINISH);
  ptrdiff_t out_len = (rc == Z_STREAM_END) ? (ptrdiff_t)s.total_out : -1;
  inflateEnd(&s);
  return out_len;
}

// fill buf[0..size) by repeating corpus_path if readable (a >32 KiB file exceeds
// DEFLATE's window so each copy exercises realistic matches), else generated code-like text
static const char* fill_corpus(uint8_t* buf, size_t size, const char* corpus_path) {
  FILE* f = corpus_path ? fopen(corpus_path, "rb") : NULL;
  if (f) {
    size_t got = fread(buf, 1, size, f);
    fclose(f);
    if (got > 0) {
      for (size_t off = got; off < size; off += got) {
        size_t chunk = (size - off < got) ? (size - off) : got;
        memcpy(buf + off, buf, chunk);
      }
      return corpus_path;
    }
  }
  static const char* const words[] = {
      "fn ",
      "isize ",
      "u32 ",
      "u64 ",
      "return ",
      "if (",
      "while (",
      "for (",
      "struct ",
      "const ",
      "window[",
      "match_",
      "length",
      "offset",
      "buffer",
      "stream",
      "crc32_",
      "huffman",
      "deflate_",
      "inflate_",
      "block_",
      "symbols",
      "header",
      "footer",
      " == 0) ",
      " != 0) ",
      " += 1;\n",
      " = 0;\n",
      " {\n  ",
      "}\n\n",
      ", ",
      " + ",
  };
  uint64_t x = 0x243f6a8885a308d3ull;
  size_t pos = 0;
  while (pos < size) {
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    const char* w = words[x & 31];
    size_t wl = strlen(w);
    if (pos + wl > size)
      wl = size - pos;
    memcpy(buf + pos, w, wl);
    pos += wl;
  }
  return "generated";
}

int main(int argc, char** argv) {
  size_t crc_size = (argc > 1 ? strtoull(argv[1], NULL, 0) : 64) << 20;
  size_t def_size = (argc > 2 ? strtoull(argv[2], NULL, 0) : 4) << 20;
  int reps = argc > 3 ? atoi(argv[3]) : BENCH_RUNS;
  const char* corpus_path = argc > 4 ? argv[4] : "tests/tools/sh.rv";
  if (reps < 1)
    reps = 1;

  // --- CRC-32 verification and benchmark ---
  uint8_t* crc_buf = (uint8_t*)malloc(crc_size);
  if (!crc_buf) {
    perror("malloc crc_buf");
    return 2;
  }
  uint64_t x = 0x9e3779b97f4a7c15ull;
  for (size_t i = 0; i < crc_size; i++) {
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    crc_buf[i] = (uint8_t)x;
  }

  // IEEE 802.3 known-answer check: CRC-32("123456789") == 0xcbf43926
  static const uint8_t kat[] = "123456789";
  uint32_t k_rv = rv_crc32(kat, 9), k_c = c_crc32(kat, 9), k_z = zlib_crc32(kat, 9);
  if (k_rv != 0xcbf43926u || k_c != 0xcbf43926u || k_z != 0xcbf43926u) {
    fprintf(stderr, "crc32 KAT mismatch: rivr=%08x c=%08x zlib=%08x\n", k_rv, k_c, k_z);
    return 1;
  }

  // every length 0..1024 at varying offsets, then the full buffer
  for (size_t n = 0; n <= 1024 + 1; n++) {
    size_t len = n <= 1024 ? n : crc_size;
    const uint8_t* p = n <= 1024 ? crc_buf + (n * 37 % 4096) : crc_buf;
    uint32_t want = zlib_crc32(p, (ptrdiff_t)len);
    uint32_t got_rv = rv_crc32(p, (ptrdiff_t)len);
    uint32_t got_c = c_crc32(p, (ptrdiff_t)len);
    if (got_rv != want || got_c != want) {
      fprintf(stderr, "crc32 mismatch at %zu bytes: want=%08x rivr=%08x c=%08x\n", len, want, got_rv, got_c);
      return 1;
    }
  }
  printf("crc32 verified for 0..1024 bytes and %zu MiB\n", crc_size >> 20);

  typedef uint32_t (*CrcFn)(const uint8_t*, ptrdiff_t);
  static const struct {
    const char* name;
    CrcFn fn;
  } crc_impls[] = {
      {"rivr", rv_crc32},
      {"C cc", c_crc32},
      {"zlib", zlib_crc32},
  };
  enum { NCRC = sizeof crc_impls / sizeof crc_impls[0] };
  double crc_best[NCRC];
  volatile uint32_t sink = 0;
  for (int k = 0; k < NCRC; k++) {
    crc_best[k] = 1e30;
    for (int r = 0; r < reps; r++) {
      double t = now();
      sink = crc_impls[k].fn(crc_buf, (ptrdiff_t)crc_size);
      t = now() - t;
      if (t < crc_best[k])
        crc_best[k] = t;
    }
  }
  (void)sink;
  printf("\nIEEE CRC-32 (%zu MiB, best of %d):\n", crc_size >> 20, reps);
  printf("%-12s %10s %8s %8s\n", "impl", "MB/s", "vs C", "vs zlib");
  for (int k = 0; k < NCRC; k++)
    printf("%-12s %10.1f %7.2fx %7.2fx\n", crc_impls[k].name, crc_size / crc_best[k] * 1e-6,
           crc_best[1] / crc_best[k], crc_best[2] / crc_best[k]);
  free(crc_buf);

  // --- DEFLATE compress & inflate verification and benchmark ---
  size_t comp_cap = def_size + (def_size >> 3) + 65536;
  uint8_t* src = (uint8_t*)malloc(def_size);
  uint8_t* rv_comp = (uint8_t*)malloc(comp_cap);
  uint8_t* z_comp = (uint8_t*)malloc(comp_cap);
  uint8_t* dec = (uint8_t*)malloc(def_size);
  if (!src || !rv_comp || !z_comp || !dec) {
    perror("malloc deflate");
    return 2;
  }

  const char* corpus_name = fill_corpus(src, def_size, corpus_path);

  ptrdiff_t rv_clen = rv_deflate(src, (ptrdiff_t)def_size, rv_comp, (ptrdiff_t)comp_cap);
  ptrdiff_t z_clen = zlib_deflate(src, (ptrdiff_t)def_size, z_comp, (ptrdiff_t)comp_cap);
  if (rv_clen <= 0 || z_clen <= 0) {
    fprintf(stderr, "deflate failed: rivr=%td zlib=%td\n", rv_clen, z_clen);
    return 1;
  }

  // cross-verify all four compress -> decompress combinations
  const struct {
    const char* label;
    const uint8_t* in;
    ptrdiff_t in_len;
    ptrdiff_t (*fn)(const uint8_t*, ptrdiff_t, uint8_t*, ptrdiff_t);
  } checks[] = {
      {"rivr -> rivr", rv_comp, rv_clen, rv_inflate},
      {"rivr -> zlib", rv_comp, rv_clen, zlib_inflate},
      {"zlib -> rivr", z_comp, z_clen, rv_inflate},
      {"zlib -> zlib", z_comp, z_clen, zlib_inflate},
  };
  for (size_t i = 0; i < sizeof checks / sizeof checks[0]; i++) {
    memset(dec, 0, def_size);
    ptrdiff_t n = checks[i].fn(checks[i].in, checks[i].in_len, dec, (ptrdiff_t)def_size);
    if (n != (ptrdiff_t)def_size || memcmp(dec, src, def_size) != 0) {
      fprintf(stderr, "round-trip mismatch (%s): got %td bytes\n", checks[i].label, n);
      return 1;
    }
  }
  printf("\ndeflate/inflate round-trip verified (%zu MiB, corpus: %s)\n", def_size >> 20, corpus_name);

  // time deflate (raw RFC 1951, level 6)
  double t_rv_def = 1e30, t_z_def = 1e30;
  for (int r = 0; r < reps; r++) {
    double t = now();
    ptrdiff_t n = rv_deflate(src, (ptrdiff_t)def_size, rv_comp, (ptrdiff_t)comp_cap);
    t = now() - t;
    if (n != rv_clen) {
      fprintf(stderr, "rivr deflate length changed\n");
      return 1;
    }
    if (t < t_rv_def)
      t_rv_def = t;
  }
  for (int r = 0; r < reps; r++) {
    double t = now();
    ptrdiff_t n = zlib_deflate(src, (ptrdiff_t)def_size, z_comp, (ptrdiff_t)comp_cap);
    t = now() - t;
    if (n != z_clen) {
      fprintf(stderr, "zlib deflate length changed\n");
      return 1;
    }
    if (t < t_z_def)
      t_z_def = t;
  }

  printf("\nDEFLATE compress (%zu MiB, raw RFC 1951 level 6, best of %d):\n", def_size >> 20, reps);
  printf("%-12s %10s %10s %8s %8s\n", "impl", "MB/s", "out bytes", "ratio", "vs zlib");
  printf("%-12s %10.1f %10td %7.2f%% %7.2fx\n", "rivr", def_size / t_rv_def * 1e-6, rv_clen,
         100.0 * rv_clen / def_size, t_z_def / t_rv_def);
  printf("%-12s %10.1f %10td %7.2f%% %7.2fx\n", "zlib", def_size / t_z_def * 1e-6, z_clen,
         100.0 * z_clen / def_size, 1.0);

  // time inflate on the same compressed stream (zlib's output) for apples-to-apples speed
  double t_rv_inf = 1e30, t_z_inf = 1e30;
  for (int r = 0; r < reps; r++) {
    double t = now();
    ptrdiff_t n = rv_inflate(z_comp, z_clen, dec, (ptrdiff_t)def_size);
    t = now() - t;
    if (n != (ptrdiff_t)def_size) {
      fprintf(stderr, "rivr inflate failed\n");
      return 1;
    }
    if (t < t_rv_inf)
      t_rv_inf = t;
  }
  for (int r = 0; r < reps; r++) {
    double t = now();
    ptrdiff_t n = zlib_inflate(z_comp, z_clen, dec, (ptrdiff_t)def_size);
    t = now() - t;
    if (n != (ptrdiff_t)def_size) {
      fprintf(stderr, "zlib inflate failed\n");
      return 1;
    }
    if (t < t_z_inf)
      t_z_inf = t;
  }

  printf("\nDEFLATE inflate (%zu MiB output, raw RFC 1951, best of %d):\n", def_size >> 20, reps);
  printf("%-12s %10s %8s\n", "impl", "MB/s", "vs zlib");
  printf("%-12s %10.1f %7.2fx\n", "rivr", def_size / t_rv_inf * 1e-6, t_z_inf / t_rv_inf);
  printf("%-12s %10.1f %7.2fx\n", "zlib", def_size / t_z_inf * 1e-6, 1.0);

  free(src);
  free(rv_comp);
  free(z_comp);
  free(dec);
  return 0;
}
