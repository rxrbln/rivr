// rivr - shared pure-C++ crypto (MD5/SHA-1/SHA-256/SHA-512/HMAC/UUID/Base64/Hex) and OpenSSL 3 dlopen bridge
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#ifndef RIVR_NO_DLOPEN
#include <dlfcn.h>
#endif

inline void vmFillCryptoRandom(uint8_t* dst, size_t n) {
  if (n == 0)
    return;
  FILE* fp = std::fopen("/dev/urandom", "rb");
  size_t got = 0;
  if (fp) {
    got = std::fread(dst, 1, n, fp);
    std::fclose(fp);
  }
  if (got < n) {
    std::random_device rd;
    for (size_t i = got; i < n; i++)
      dst[i] = (uint8_t)(rd() & 0xff);
  }
}

inline std::string vmUuidV4() {
  uint8_t b[16];
  vmFillCryptoRandom(b, sizeof(b));
  b[6] = (uint8_t)((b[6] & 0x0f) | 0x40);
  b[8] = (uint8_t)((b[8] & 0x3f) | 0x80);
  char buf[40];
  std::snprintf(buf, sizeof(buf), "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
  return buf;
}

inline uint32_t vmRotl32(uint32_t x, int r) { return (x << r) | (x >> (32 - r)); }
inline uint32_t vmRotr32(uint32_t x, int r) { return (x >> r) | (x << (32 - r)); }
inline uint64_t vmRotr64(uint64_t x, int r) { return (x >> r) | (x << (64 - r)); }

// RFC 1321 MD5
inline std::vector<uint8_t> vmHashMd5(const uint8_t* data, size_t len) {
  static constexpr uint32_t kT[64] = {
      0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
      0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
      0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
      0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
      0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
      0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
      0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
      0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
  static constexpr int kS[64] = {
      7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
      5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
      4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
      6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
  std::vector<uint8_t> m(data, data + len);
  m.push_back(0x80);
  while ((m.size() % 64) != 56)
    m.push_back(0);
  uint64_t bits = (uint64_t)len * 8ULL;
  for (int i = 0; i < 8; i++)
    m.push_back((uint8_t)((bits >> (i * 8)) & 0xff));
  uint32_t a0 = 0x67452301, b0 = 0xefcdab89, c0 = 0x98badcfe, d0 = 0x10325476;
  for (size_t off = 0; off < m.size(); off += 64) {
    uint32_t M[16];
    for (int i = 0; i < 16; i++)
      M[i] = (uint32_t)m[off + i * 4] | ((uint32_t)m[off + i * 4 + 1] << 8) |
             ((uint32_t)m[off + i * 4 + 2] << 16) | ((uint32_t)m[off + i * 4 + 3] << 24);
    uint32_t A = a0, B = b0, C = c0, D = d0;
    for (int i = 0; i < 64; i++) {
      uint32_t F = 0, g = 0;
      if (i < 16) {
        F = (B & C) | ((~B) & D);
        g = (uint32_t)i;
      } else if (i < 32) {
        F = (D & B) | ((~D) & C);
        g = (uint32_t)((5 * i + 1) & 15);
      } else if (i < 48) {
        F = B ^ C ^ D;
        g = (uint32_t)((3 * i + 5) & 15);
      } else {
        F = C ^ (B | (~D));
        g = (uint32_t)((7 * i) & 15);
      }
      uint32_t tmp = D;
      D = C;
      C = B;
      B = B + vmRotl32(A + F + kT[i] + M[g], kS[i]);
      A = tmp;
    }
    a0 += A;
    b0 += B;
    c0 += C;
    d0 += D;
  }
  std::vector<uint8_t> out(16);
  uint32_t st[4] = {a0, b0, c0, d0};
  for (int i = 0; i < 4; i++)
    for (int j = 0; j < 4; j++)
      out[i * 4 + j] = (uint8_t)((st[i] >> (j * 8)) & 0xff);
  return out;
}

// FIPS 180-4 SHA-1
inline std::vector<uint8_t> vmHashSha1(const uint8_t* data, size_t len) {
  std::vector<uint8_t> m(data, data + len);
  m.push_back(0x80);
  while ((m.size() % 64) != 56)
    m.push_back(0);
  uint64_t bits = (uint64_t)len * 8ULL;
  for (int i = 7; i >= 0; i--)
    m.push_back((uint8_t)((bits >> (i * 8)) & 0xff));
  uint32_t h0 = 0x67452301, h1 = 0xefcdab89, h2 = 0x98badcfe, h3 = 0x10325476, h4 = 0xc3d2e1f0;
  for (size_t off = 0; off < m.size(); off += 64) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++)
      w[i] = ((uint32_t)m[off + i * 4] << 24) | ((uint32_t)m[off + i * 4 + 1] << 16) |
             ((uint32_t)m[off + i * 4 + 2] << 8) | (uint32_t)m[off + i * 4 + 3];
    for (int i = 16; i < 80; i++)
      w[i] = vmRotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
    for (int i = 0; i < 80; i++) {
      uint32_t f = 0, k = 0;
      if (i < 20) {
        f = (b & c) | ((~b) & d);
        k = 0x5a827999;
      } else if (i < 40) {
        f = b ^ c ^ d;
        k = 0x6ed9eba1;
      } else if (i < 60) {
        f = (b & c) | (b & d) | (c & d);
        k = 0x8f1bbcdc;
      } else {
        f = b ^ c ^ d;
        k = 0xca62c1d6;
      }
      uint32_t tmp = vmRotl32(a, 5) + f + e + k + w[i];
      e = d;
      d = c;
      c = vmRotl32(b, 30);
      b = a;
      a = tmp;
    }
    h0 += a;
    h1 += b;
    h2 += c;
    h3 += d;
    h4 += e;
  }
  std::vector<uint8_t> out(20);
  uint32_t st[5] = {h0, h1, h2, h3, h4};
  for (int i = 0; i < 5; i++)
    for (int j = 0; j < 4; j++)
      out[i * 4 + j] = (uint8_t)((st[i] >> ((3 - j) * 8)) & 0xff);
  return out;
}

// FIPS 180-4 SHA-256
inline std::vector<uint8_t> vmHashSha256(const uint8_t* data, size_t len) {
  static constexpr uint32_t kK[64] = {
      0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
      0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
      0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
      0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
      0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
      0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
      0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
      0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
  std::vector<uint8_t> m(data, data + len);
  m.push_back(0x80);
  while ((m.size() % 64) != 56)
    m.push_back(0);
  uint64_t bits = (uint64_t)len * 8ULL;
  for (int i = 7; i >= 0; i--)
    m.push_back((uint8_t)((bits >> (i * 8)) & 0xff));
  uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  for (size_t off = 0; off < m.size(); off += 64) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
      w[i] = ((uint32_t)m[off + i * 4] << 24) | ((uint32_t)m[off + i * 4 + 1] << 16) |
             ((uint32_t)m[off + i * 4 + 2] << 8) | (uint32_t)m[off + i * 4 + 3];
    for (int i = 16; i < 64; i++) {
      uint32_t s0 = vmRotr32(w[i - 15], 7) ^ vmRotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
      uint32_t s1 = vmRotr32(w[i - 2], 17) ^ vmRotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
      uint32_t S1 = vmRotr32(e, 6) ^ vmRotr32(e, 11) ^ vmRotr32(e, 25);
      uint32_t ch = (e & f) ^ ((~e) & g);
      uint32_t t1 = hh + S1 + ch + kK[i] + w[i];
      uint32_t S0 = vmRotr32(a, 2) ^ vmRotr32(a, 13) ^ vmRotr32(a, 22);
      uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      uint32_t t2 = S0 + maj;
      hh = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += hh;
  }
  std::vector<uint8_t> out(32);
  for (int i = 0; i < 8; i++)
    for (int j = 0; j < 4; j++)
      out[i * 4 + j] = (uint8_t)((h[i] >> ((3 - j) * 8)) & 0xff);
  return out;
}

// FIPS 180-4 SHA-512
inline std::vector<uint8_t> vmHashSha512(const uint8_t* data, size_t len) {
  static constexpr uint64_t kK[80] = {
      0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
      0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
      0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
      0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
      0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
      0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
      0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
      0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
      0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
      0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
      0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
      0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
      0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
      0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
      0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
      0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
      0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
      0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
      0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
      0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL};
  std::vector<uint8_t> m(data, data + len);
  m.push_back(0x80);
  while ((m.size() % 128) != 112)
    m.push_back(0);
  for (int i = 0; i < 8; i++)
    m.push_back(0);
  uint64_t bits = (uint64_t)len * 8ULL;
  for (int i = 7; i >= 0; i--)
    m.push_back((uint8_t)((bits >> (i * 8)) & 0xff));
  uint64_t h[8] = {
      0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
      0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL};
  for (size_t off = 0; off < m.size(); off += 128) {
    uint64_t w[80];
    for (int i = 0; i < 16; i++) {
      uint64_t v = 0;
      for (int j = 0; j < 8; j++)
        v = (v << 8) | m[off + i * 8 + j];
      w[i] = v;
    }
    for (int i = 16; i < 80; i++) {
      uint64_t s0 = vmRotr64(w[i - 15], 1) ^ vmRotr64(w[i - 15], 8) ^ (w[i - 15] >> 7);
      uint64_t s1 = vmRotr64(w[i - 2], 19) ^ vmRotr64(w[i - 2], 61) ^ (w[i - 2] >> 6);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint64_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 80; i++) {
      uint64_t S1 = vmRotr64(e, 14) ^ vmRotr64(e, 18) ^ vmRotr64(e, 41);
      uint64_t ch = (e & f) ^ ((~e) & g);
      uint64_t t1 = hh + S1 + ch + kK[i] + w[i];
      uint64_t S0 = vmRotr64(a, 28) ^ vmRotr64(a, 34) ^ vmRotr64(a, 39);
      uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
      uint64_t t2 = S0 + maj;
      hh = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += hh;
  }
  std::vector<uint8_t> out(64);
  for (int i = 0; i < 8; i++)
    for (int j = 0; j < 8; j++)
      out[i * 8 + j] = (uint8_t)((h[i] >> ((7 - j) * 8)) & 0xff);
  return out;
}

enum VmHashAlg : uint8_t { VM_HASH_SHA256 = 0,
                           VM_HASH_SHA512 = 1,
                           VM_HASH_SHA1 = 2,
                           VM_HASH_MD5 = 3 };

inline int vmParseHashAlg(std::string_view name) {
  std::string s;
  s.reserve(name.size());
  for (char ch : name)
    s.push_back((char)((ch >= 'A' && ch <= 'Z') ? (ch + 32) : ch));
  if (s == "sha256" || s == "sha-256")
    return VM_HASH_SHA256;
  if (s == "sha512" || s == "sha-512")
    return VM_HASH_SHA512;
  if (s == "sha1" || s == "sha-1")
    return VM_HASH_SHA1;
  if (s == "md5")
    return VM_HASH_MD5;
  return -1;
}

inline size_t vmHashBlockSize(uint8_t alg) { return alg == VM_HASH_SHA512 ? 128 : 64; }

inline std::vector<uint8_t> vmComputeHash(uint8_t alg, const uint8_t* data, size_t len) {
  if (alg == VM_HASH_SHA256)
    return vmHashSha256(data, len);
  if (alg == VM_HASH_SHA512)
    return vmHashSha512(data, len);
  if (alg == VM_HASH_SHA1)
    return vmHashSha1(data, len);
  return vmHashMd5(data, len);
}

// RFC 2104 HMAC
inline std::vector<uint8_t> vmComputeHmac(uint8_t alg, const uint8_t* key, size_t keyLen, const uint8_t* msg,
                                          size_t msgLen) {
  size_t bs = vmHashBlockSize(alg);
  std::vector<uint8_t> k(bs, 0);
  if (keyLen > bs) {
    auto hk = vmComputeHash(alg, key, keyLen);
    std::memcpy(k.data(), hk.data(), hk.size());
  } else if (keyLen) {
    std::memcpy(k.data(), key, keyLen);
  }
  std::vector<uint8_t> inner(bs + msgLen);
  for (size_t i = 0; i < bs; i++)
    inner[i] = k[i] ^ 0x36;
  if (msgLen)
    std::memcpy(inner.data() + bs, msg, msgLen);
  auto ih = vmComputeHash(alg, inner.data(), inner.size());
  std::vector<uint8_t> outer(bs + ih.size());
  for (size_t i = 0; i < bs; i++)
    outer[i] = k[i] ^ 0x5c;
  std::memcpy(outer.data() + bs, ih.data(), ih.size());
  return vmComputeHash(alg, outer.data(), outer.size());
}

// RFC 4648 Base64 / Base64URL and Hex codecs.
inline std::string vmBase64Encode(const uint8_t* data, size_t n, bool isUrl = false, bool doPad = true) {
  const char* alpha = isUrl ? "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"
                            : "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(((n + 2) / 3) * 4);
  for (size_t i = 0; i < n; i += 3) {
    uint32_t v = (uint32_t)data[i] << 16;
    if (i + 1 < n)
      v |= (uint32_t)data[i + 1] << 8;
    if (i + 2 < n)
      v |= (uint32_t)data[i + 2];
    out.push_back(alpha[(v >> 18) & 63]);
    out.push_back(alpha[(v >> 12) & 63]);
    if (i + 1 < n)
      out.push_back(alpha[(v >> 6) & 63]);
    else if (doPad)
      out.push_back('=');
    if (i + 2 < n)
      out.push_back(alpha[v & 63]);
    else if (doPad)
      out.push_back('=');
  }
  return out;
}

inline int vmBase64Val(uint8_t c, bool isUrl) {
  if (c >= 'A' && c <= 'Z')
    return c - 'A';
  if (c >= 'a' && c <= 'z')
    return c - 'a' + 26;
  if (c >= '0' && c <= '9')
    return c - '0' + 52;
  if (c == '+' || (isUrl && c == '-'))
    return 62;
  if (c == '/' || (isUrl && c == '_'))
    return 63;
  return -1;
}

inline std::vector<uint8_t> vmBase64Decode(const uint8_t* data, size_t n, bool isUrl = false) {
  std::vector<uint8_t> out;
  out.reserve((n * 3) / 4);
  uint32_t buf = 0;
  int bits = 0;
  for (size_t i = 0; i < n; i++) {
    uint8_t c = data[i];
    if (c == '=' || c == ' ' || c == '\t' || c == '\r' || c == '\n')
      continue;
    int v = vmBase64Val(c, isUrl);
    if (v < 0)
      continue;
    buf = (buf << 6) | (uint32_t)v;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back((uint8_t)((buf >> bits) & 0xff));
    }
  }
  return out;
}

inline std::string vmHexEncode(const uint8_t* data, size_t n, bool upper = false) {
  const char* hd = upper ? "0123456789ABCDEF" : "0123456789abcdef";
  std::string out;
  out.reserve(n * 2);
  for (size_t i = 0; i < n; i++) {
    out.push_back(hd[data[i] >> 4]);
    out.push_back(hd[data[i] & 0xf]);
  }
  return out;
}

inline int vmHexVal(uint8_t c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

// Shared dynamic OpenSSL 3 libcrypto bridge (zero extra link flags).
struct VmOpenSSLCrypto {
  using EVP_CIPHER_CTX = void;
  using EVP_CIPHER = void;
  using EVP_MD = void;
  using EVP_MD_CTX = void;
  using EVP_PKEY = void;
  using EVP_PKEY_CTX = void;

  static constexpr int kEvpCtrlAeadSetIvlen = 0x9;
  static constexpr int kEvpCtrlAeadGetTag = 0x10;
  static constexpr int kEvpCtrlAeadSetTag = 0x11;
  static constexpr int kEvpPkeyRsa = 6;
  static constexpr int kEvpPkeyEd25519 = 1087;

  void* hCrypto = nullptr;
  bool tried = false;
  bool ok = false;
  std::string errMsg;

  EVP_CIPHER_CTX* (*pEVP_CIPHER_CTX_new)() = nullptr;
  void (*pEVP_CIPHER_CTX_free)(EVP_CIPHER_CTX*) = nullptr;
  const EVP_CIPHER* (*pEVP_get_cipherbyname)(const char*) = nullptr;
  const EVP_CIPHER* (*pEVP_aes_128_gcm)() = nullptr;
  const EVP_CIPHER* (*pEVP_aes_192_gcm)() = nullptr;
  const EVP_CIPHER* (*pEVP_aes_256_gcm)() = nullptr;
  const EVP_CIPHER* (*pEVP_aes_128_cbc)() = nullptr;
  const EVP_CIPHER* (*pEVP_aes_192_cbc)() = nullptr;
  const EVP_CIPHER* (*pEVP_aes_256_cbc)() = nullptr;
  const EVP_CIPHER* (*pEVP_aes_128_ctr)() = nullptr;
  const EVP_CIPHER* (*pEVP_aes_192_ctr)() = nullptr;
  const EVP_CIPHER* (*pEVP_aes_256_ctr)() = nullptr;
  const EVP_CIPHER* (*pEVP_aes_128_ecb)() = nullptr;
  const EVP_CIPHER* (*pEVP_aes_192_ecb)() = nullptr;
  const EVP_CIPHER* (*pEVP_aes_256_ecb)() = nullptr;
  const EVP_CIPHER* (*pEVP_chacha20_poly1305)() = nullptr;
  int (*pEVP_EncryptInit_ex)(EVP_CIPHER_CTX*, const EVP_CIPHER*, void*, const unsigned char*,
                             const unsigned char*) = nullptr;
  int (*pEVP_EncryptUpdate)(EVP_CIPHER_CTX*, unsigned char*, int*, const unsigned char*, int) = nullptr;
  int (*pEVP_EncryptFinal_ex)(EVP_CIPHER_CTX*, unsigned char*, int*) = nullptr;
  int (*pEVP_DecryptInit_ex)(EVP_CIPHER_CTX*, const EVP_CIPHER*, void*, const unsigned char*,
                             const unsigned char*) = nullptr;
  int (*pEVP_DecryptUpdate)(EVP_CIPHER_CTX*, unsigned char*, int*, const unsigned char*, int) = nullptr;
  int (*pEVP_DecryptFinal_ex)(EVP_CIPHER_CTX*, unsigned char*, int*) = nullptr;
  int (*pEVP_CIPHER_CTX_ctrl)(EVP_CIPHER_CTX*, int, int, void*) = nullptr;
  int (*pEVP_CIPHER_CTX_set_padding)(EVP_CIPHER_CTX*, int) = nullptr;
  const EVP_MD* (*pEVP_get_digestbyname)(const char*) = nullptr;
  const EVP_MD* (*pEVP_sha1)() = nullptr;
  const EVP_MD* (*pEVP_sha256)() = nullptr;
  const EVP_MD* (*pEVP_sha384)() = nullptr;
  const EVP_MD* (*pEVP_sha512)() = nullptr;
  int (*pPKCS5_PBKDF2_HMAC)(const char*, int, const unsigned char*, int, int, const EVP_MD*, int,
                            unsigned char*) = nullptr;
  int (*pEVP_PBE_scrypt)(const char*, size_t, const unsigned char*, size_t, uint64_t, uint64_t, uint64_t, uint64_t,
                         unsigned char*, size_t) = nullptr;
  EVP_PKEY_CTX* (*pEVP_PKEY_CTX_new_id)(int, void*) = nullptr;
  void (*pEVP_PKEY_CTX_free)(EVP_PKEY_CTX*) = nullptr;
  int (*pEVP_PKEY_keygen_init)(EVP_PKEY_CTX*) = nullptr;
  int (*pEVP_PKEY_keygen)(EVP_PKEY_CTX*, EVP_PKEY**) = nullptr;
  int (*pEVP_PKEY_CTX_set_rsa_keygen_bits)(EVP_PKEY_CTX*, int) = nullptr;
  void (*pEVP_PKEY_free)(EVP_PKEY*) = nullptr;
  int (*pEVP_PKEY_up_ref)(EVP_PKEY*) = nullptr;
  EVP_MD_CTX* (*pEVP_MD_CTX_new)() = nullptr;
  void (*pEVP_MD_CTX_free)(EVP_MD_CTX*) = nullptr;
  int (*pEVP_DigestSignInit)(EVP_MD_CTX*, EVP_PKEY_CTX**, const EVP_MD*, void*, EVP_PKEY*) = nullptr;
  int (*pEVP_DigestSign)(EVP_MD_CTX*, unsigned char*, size_t*, const unsigned char*, size_t) = nullptr;
  int (*pEVP_DigestVerifyInit)(EVP_MD_CTX*, EVP_PKEY_CTX**, const EVP_MD*, void*, EVP_PKEY*) = nullptr;
  int (*pEVP_DigestVerify)(EVP_MD_CTX*, const unsigned char*, size_t, const unsigned char*, size_t) = nullptr;
  int (*pi2d_PUBKEY)(const EVP_PKEY*, unsigned char**) = nullptr;
  int (*pi2d_PrivateKey)(const EVP_PKEY*, unsigned char**) = nullptr;
  void (*pCRYPTO_free)(void*, const char*, int) = nullptr;
  unsigned long (*pERR_get_error)() = nullptr;
  void (*pERR_error_string_n)(unsigned long, char*, size_t) = nullptr;

  template <class Fn>
  static bool loadSym(void* h, const char* name, Fn& dst) {
    void* p = nullptr;
#ifndef RIVR_NO_DLOPEN
    p = ::dlsym(h, name);
#else
    (void)h;
    (void)name;
#endif
    std::memcpy(&dst, &p, sizeof(dst));
    return p != nullptr;
  }

  std::string lastErr() const {
    if (!pERR_get_error || !pERR_error_string_n)
      return "OpenSSL error";
    unsigned long e = pERR_get_error();
    if (!e)
      return "OpenSSL error";
    char buf[256] = {};
    pERR_error_string_n(e, buf, sizeof(buf));
    return buf;
  }

  bool ensure() {
    if (tried)
      return ok;
    tried = true;
#ifdef RIVR_NO_DLOPEN
    errMsg = "OpenSSL dlopen support disabled";
    return false;
#else
    hCrypto = ::dlopen("libcrypto.so.3", RTLD_LAZY | RTLD_LOCAL);
    if (!hCrypto)
      hCrypto = ::dlopen("libcrypto.so", RTLD_LAZY | RTLD_LOCAL);
    if (!hCrypto) {
      const char* dlErr = ::dlerror();
      errMsg = std::string("Cannot load libcrypto.so.3: ") + (dlErr ? dlErr : "unknown");
      return false;
    }
    bool c = true;
    c &= loadSym(hCrypto, "EVP_CIPHER_CTX_new", pEVP_CIPHER_CTX_new);
    c &= loadSym(hCrypto, "EVP_CIPHER_CTX_free", pEVP_CIPHER_CTX_free);
    loadSym(hCrypto, "EVP_get_cipherbyname", pEVP_get_cipherbyname);
    c &= loadSym(hCrypto, "EVP_aes_128_gcm", pEVP_aes_128_gcm);
    c &= loadSym(hCrypto, "EVP_aes_192_gcm", pEVP_aes_192_gcm);
    c &= loadSym(hCrypto, "EVP_aes_256_gcm", pEVP_aes_256_gcm);
    c &= loadSym(hCrypto, "EVP_aes_128_cbc", pEVP_aes_128_cbc);
    c &= loadSym(hCrypto, "EVP_aes_192_cbc", pEVP_aes_192_cbc);
    c &= loadSym(hCrypto, "EVP_aes_256_cbc", pEVP_aes_256_cbc);
    c &= loadSym(hCrypto, "EVP_aes_128_ctr", pEVP_aes_128_ctr);
    c &= loadSym(hCrypto, "EVP_aes_192_ctr", pEVP_aes_192_ctr);
    c &= loadSym(hCrypto, "EVP_aes_256_ctr", pEVP_aes_256_ctr);
    loadSym(hCrypto, "EVP_aes_128_ecb", pEVP_aes_128_ecb);
    loadSym(hCrypto, "EVP_aes_192_ecb", pEVP_aes_192_ecb);
    loadSym(hCrypto, "EVP_aes_256_ecb", pEVP_aes_256_ecb);
    loadSym(hCrypto, "EVP_chacha20_poly1305", pEVP_chacha20_poly1305);
    c &= loadSym(hCrypto, "EVP_EncryptInit_ex", pEVP_EncryptInit_ex);
    c &= loadSym(hCrypto, "EVP_EncryptUpdate", pEVP_EncryptUpdate);
    c &= loadSym(hCrypto, "EVP_EncryptFinal_ex", pEVP_EncryptFinal_ex);
    c &= loadSym(hCrypto, "EVP_DecryptInit_ex", pEVP_DecryptInit_ex);
    c &= loadSym(hCrypto, "EVP_DecryptUpdate", pEVP_DecryptUpdate);
    c &= loadSym(hCrypto, "EVP_DecryptFinal_ex", pEVP_DecryptFinal_ex);
    c &= loadSym(hCrypto, "EVP_CIPHER_CTX_ctrl", pEVP_CIPHER_CTX_ctrl);
    c &= loadSym(hCrypto, "EVP_CIPHER_CTX_set_padding", pEVP_CIPHER_CTX_set_padding);
    loadSym(hCrypto, "EVP_get_digestbyname", pEVP_get_digestbyname);
    c &= loadSym(hCrypto, "EVP_sha1", pEVP_sha1);
    c &= loadSym(hCrypto, "EVP_sha256", pEVP_sha256);
    loadSym(hCrypto, "EVP_sha384", pEVP_sha384);
    c &= loadSym(hCrypto, "EVP_sha512", pEVP_sha512);
    loadSym(hCrypto, "PKCS5_PBKDF2_HMAC", pPKCS5_PBKDF2_HMAC);
    loadSym(hCrypto, "EVP_PBE_scrypt", pEVP_PBE_scrypt);
    c &= loadSym(hCrypto, "EVP_PKEY_CTX_new_id", pEVP_PKEY_CTX_new_id);
    c &= loadSym(hCrypto, "EVP_PKEY_CTX_free", pEVP_PKEY_CTX_free);
    c &= loadSym(hCrypto, "EVP_PKEY_keygen_init", pEVP_PKEY_keygen_init);
    c &= loadSym(hCrypto, "EVP_PKEY_keygen", pEVP_PKEY_keygen);
    loadSym(hCrypto, "EVP_PKEY_CTX_set_rsa_keygen_bits", pEVP_PKEY_CTX_set_rsa_keygen_bits);
    c &= loadSym(hCrypto, "EVP_PKEY_free", pEVP_PKEY_free);
    loadSym(hCrypto, "EVP_PKEY_up_ref", pEVP_PKEY_up_ref);
    c &= loadSym(hCrypto, "EVP_MD_CTX_new", pEVP_MD_CTX_new);
    c &= loadSym(hCrypto, "EVP_MD_CTX_free", pEVP_MD_CTX_free);
    c &= loadSym(hCrypto, "EVP_DigestSignInit", pEVP_DigestSignInit);
    c &= loadSym(hCrypto, "EVP_DigestSign", pEVP_DigestSign);
    c &= loadSym(hCrypto, "EVP_DigestVerifyInit", pEVP_DigestVerifyInit);
    c &= loadSym(hCrypto, "EVP_DigestVerify", pEVP_DigestVerify);
    loadSym(hCrypto, "i2d_PUBKEY", pi2d_PUBKEY);
    loadSym(hCrypto, "i2d_PrivateKey", pi2d_PrivateKey);
    loadSym(hCrypto, "CRYPTO_free", pCRYPTO_free);
    loadSym(hCrypto, "ERR_get_error", pERR_get_error);
    loadSym(hCrypto, "ERR_error_string_n", pERR_error_string_n);
    ok = c;
    if (!ok)
      errMsg = "Missing required EVP symbols in libcrypto";
    return ok;
#endif
  }
};
