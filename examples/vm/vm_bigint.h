// rivr - shared arbitrary-precision base-2^32 integer arithmetic for example VMs
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct VmBigInt {
  bool neg = false;
  std::vector<uint32_t> d;  // little-endian base-2^32 magnitude limbs

  static void trim(std::vector<uint32_t>& a) {
    while (!a.empty() && a.back() == 0)
      a.pop_back();
  }

  void norm() {
    trim(d);
    if (d.empty())
      neg = false;
  }

  bool isZero() const { return d.empty(); }
  int signum() const { return d.empty() ? 0 : (neg ? -1 : 1); }

  // Unsigned magnitude operations
  static int cmpMag(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b) {
    if (a.size() != b.size())
      return a.size() < b.size() ? -1 : 1;
    for (size_t i = a.size(); i-- > 0;)
      if (a[i] != b[i])
        return a[i] < b[i] ? -1 : 1;
    return 0;
  }

  static std::vector<uint32_t> addMag(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b) {
    size_t n = std::max(a.size(), b.size());
    std::vector<uint32_t> r(n, 0);
    uint64_t carry = 0;
    for (size_t i = 0; i < n; i++) {
      uint64_t sum = carry + (i < a.size() ? a[i] : 0) + (i < b.size() ? b[i] : 0);
      r[i] = (uint32_t)sum;
      carry = sum >> 32;
    }
    if (carry)
      r.push_back((uint32_t)carry);
    return r;
  }

  // Assumes a >= b.
  static std::vector<uint32_t> subMag(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b) {
    std::vector<uint32_t> r(a.size(), 0);
    uint64_t borrow = 0;
    for (size_t i = 0; i < a.size(); i++) {
      uint64_t ai = a[i];
      uint64_t bi = (i < b.size() ? (uint64_t)b[i] : 0ULL) + borrow;
      r[i] = (uint32_t)(ai - bi);
      borrow = ai < bi ? 1ULL : 0ULL;
    }
    trim(r);
    return r;
  }

  static std::vector<uint32_t> mulMag(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b) {
    if (a.empty() || b.empty())
      return {};
    std::vector<uint32_t> r(a.size() + b.size(), 0);
    for (size_t i = 0; i < a.size(); i++) {
      uint64_t carry = 0, ai = a[i];
      for (size_t j = 0; j < b.size(); j++) {
        uint64_t prod = ai * b[j] + r[i + j] + carry;
        r[i + j] = (uint32_t)prod;
        carry = prod >> 32;
      }
      r[i + b.size()] += (uint32_t)carry;
    }
    trim(r);
    return r;
  }

  static uint32_t divModU32(std::vector<uint32_t>& a, uint32_t div) {
    uint64_t rem = 0;
    for (size_t i = a.size(); i-- > 0;) {
      uint64_t cur = (rem << 32) | a[i];
      a[i] = (uint32_t)(cur / div);
      rem = cur % div;
    }
    trim(a);
    return (uint32_t)rem;
  }

  // Knuth Algorithm D (TAOCP Vol. 2, 4.3.1): exact base-2^32 unsigned division with remainder.
  static bool divModMag(const std::vector<uint32_t>& u, const std::vector<uint32_t>& v,
                        std::vector<uint32_t>& q, std::vector<uint32_t>& r) {
    if (v.empty())
      return false;
    int c = cmpMag(u, v);
    if (c < 0) {
      q.clear();
      r = u;
      return true;
    }
    if (c == 0) {
      q = {1};
      r.clear();
      return true;
    }
    if (v.size() == 1) {
      q = u;
      uint32_t rem = divModU32(q, v[0]);
      r.clear();
      if (rem)
        r.push_back(rem);
      return true;
    }
    size_t n = v.size();
    size_t m = u.size() - n;
    int s = __builtin_clz(v.back());
    std::vector<uint32_t> vn(n, 0);
    if (s) {
      for (size_t i = n - 1; i > 0; i--)
        vn[i] = (v[i] << s) | (v[i - 1] >> (32 - s));
      vn[0] = v[0] << s;
    } else {
      vn = v;
    }

    std::vector<uint32_t> un(u.size() + 1, 0);
    if (s) {
      un[u.size()] = u.back() >> (32 - s);
      for (size_t i = u.size() - 1; i > 0; i--)
        un[i] = (u[i] << s) | (u[i - 1] >> (32 - s));
      un[0] = u[0] << s;
    } else {
      for (size_t i = 0; i < u.size(); i++)
        un[i] = u[i];
    }

    q.assign(m + 1, 0);
    constexpr uint64_t kBase = 1ULL << 32;
    for (size_t j = m + 1; j-- > 0;) {
      uint64_t num = ((uint64_t)un[j + n] << 32) | un[j + n - 1];
      uint64_t qhat = num / vn[n - 1];
      uint64_t rhat = num % vn[n - 1];
      while (qhat >= kBase || qhat * vn[n - 2] > ((rhat << 32) | un[j + n - 2])) {
        qhat--;
        rhat += vn[n - 1];
        if (rhat >= kBase)
          break;
      }
      uint64_t borrow = 0;
      for (size_t i = 0; i < n; i++) {
        uint64_t p = qhat * vn[i] + borrow;
        uint32_t lo = (uint32_t)p;
        borrow = (p >> 32) + (un[j + i] < lo ? 1ULL : 0ULL);
        un[j + i] -= lo;
      }
      bool underflow = un[j + n] < borrow;
      un[j + n] = (uint32_t)(un[j + n] - borrow);
      q[j] = (uint32_t)qhat;
      if (underflow) {
        q[j]--;
        uint64_t carry = 0;
        for (size_t i = 0; i < n; i++) {
          uint64_t sum = (uint64_t)un[j + i] + vn[i] + carry;
          un[j + i] = (uint32_t)sum;
          carry = sum >> 32;
        }
        un[j + n] += (uint32_t)carry;
      }
    }
    trim(q);
    r.assign(n, 0);
    if (s) {
      for (size_t i = 0; i < n - 1; i++)
        r[i] = (un[i] >> s) | (un[i + 1] << (32 - s));
      r[n - 1] = un[n - 1] >> s;
    } else {
      for (size_t i = 0; i < n; i++)
        r[i] = un[i];
    }
    trim(r);
    return true;
  }

  // Signed arithmetic operations
  static int cmp(const VmBigInt& a, const VmBigInt& b) {
    if (a.neg != b.neg)
      return a.neg ? -1 : 1;
    int c = cmpMag(a.d, b.d);
    return a.neg ? -c : c;
  }

  static VmBigInt negate(VmBigInt a) {
    if (!a.isZero())
      a.neg = !a.neg;
    return a;
  }

  static VmBigInt abs(VmBigInt a) {
    a.neg = false;
    return a;
  }

  static VmBigInt add(const VmBigInt& a, const VmBigInt& b) {
    VmBigInt r;
    if (a.neg == b.neg) {
      r.neg = a.neg;
      r.d = addMag(a.d, b.d);
    } else {
      int c = cmpMag(a.d, b.d);
      if (c == 0)
        return r;
      if (c > 0) {
        r.neg = a.neg;
        r.d = subMag(a.d, b.d);
      } else {
        r.neg = b.neg;
        r.d = subMag(b.d, a.d);
      }
    }
    r.norm();
    return r;
  }

  static VmBigInt sub(const VmBigInt& a, const VmBigInt& b) { return add(a, negate(b)); }

  static VmBigInt mul(const VmBigInt& a, const VmBigInt& b) {
    VmBigInt r;
    r.d = mulMag(a.d, b.d);
    r.neg = a.neg != b.neg;
    r.norm();
    return r;
  }

  static bool divMod(const VmBigInt& a, const VmBigInt& b, VmBigInt& q, VmBigInt& r) {
    if (!divModMag(a.d, b.d, q.d, r.d))
      return false;
    q.neg = a.neg != b.neg;
    r.neg = a.neg;
    q.norm();
    r.norm();
    return true;
  }

  static VmBigInt pow(VmBigInt base, uint64_t exp) {
    VmBigInt res = fromU64(1);
    while (exp > 0) {
      if (exp & 1)
        res = mul(res, base);
      exp >>= 1;
      if (exp)
        base = mul(base, base);
    }
    return res;
  }

  static VmBigInt gcd(const VmBigInt& a, const VmBigInt& b) {
    std::vector<uint32_t> x = a.d, y = b.d;
    while (!y.empty()) {
      std::vector<uint32_t> q, r;
      divModMag(x, y, q, r);
      x = std::move(y);
      y = std::move(r);
    }
    VmBigInt res;
    res.d = std::move(x);
    res.norm();
    return res;
  }

  // Two's-complement bitwise and shift operations
  static std::vector<uint32_t> toTwos(const VmBigInt& a, size_t n, uint32_t& signExt) {
    std::vector<uint32_t> r(n, 0);
    for (size_t i = 0; i < std::min(n, a.d.size()); i++)
      r[i] = a.d[i];
    if (!a.neg) {
      signExt = 0;
      return r;
    }
    signExt = ~0u;
    uint64_t carry = 1;
    for (size_t i = 0; i < n; i++) {
      uint64_t v = (uint64_t)(~r[i]) + carry;
      r[i] = (uint32_t)v;
      carry = v >> 32;
    }
    return r;
  }

  static VmBigInt bitwise(const VmBigInt& a, const VmBigInt& b, int op) {
    size_t n = std::max(a.d.size(), b.d.size()) + 1;
    uint32_t sa = 0, sb = 0;
    std::vector<uint32_t> ta = toTwos(a, n, sa), tb = toTwos(b, n, sb), tr(n, 0);
    uint32_t sr = (op == 0) ? (sa & sb) : (op == 1) ? (sa | sb)
                                                    : (sa ^ sb);
    for (size_t i = 0; i < n; i++)
      tr[i] = (op == 0) ? (ta[i] & tb[i]) : (op == 1) ? (ta[i] | tb[i])
                                                      : (ta[i] ^ tb[i]);
    VmBigInt r;
    if (sr) {
      r.neg = true;
      uint64_t carry = 1;
      for (size_t i = 0; i < n; i++) {
        uint64_t v = (uint64_t)(~tr[i]) + carry;
        tr[i] = (uint32_t)v;
        carry = v >> 32;
      }
    }
    r.d = std::move(tr);
    r.norm();
    return r;
  }

  static VmBigInt bitAnd(const VmBigInt& a, const VmBigInt& b) { return bitwise(a, b, 0); }
  static VmBigInt bitOr(const VmBigInt& a, const VmBigInt& b) { return bitwise(a, b, 1); }
  static VmBigInt bitXor(const VmBigInt& a, const VmBigInt& b) { return bitwise(a, b, 2); }
  static VmBigInt bitNot(const VmBigInt& a) { return negate(add(a, fromU64(1))); }

  static VmBigInt shl(const VmBigInt& a, uint64_t bits) {
    if (a.isZero() || bits == 0)
      return a;
    size_t wsh = (size_t)(bits >> 5), bsh = (size_t)(bits & 31);
    VmBigInt r;
    r.neg = a.neg;
    r.d.assign(wsh + a.d.size() + 1, 0);
    uint32_t carry = 0;
    for (size_t i = 0; i < a.d.size(); i++) {
      uint64_t v = ((uint64_t)a.d[i] << bsh) | carry;
      r.d[wsh + i] = (uint32_t)v;
      carry = (uint32_t)(v >> 32);
    }
    r.d[wsh + a.d.size()] = carry;
    r.norm();
    return r;
  }

  static VmBigInt shr(const VmBigInt& a, uint64_t bits) {
    if (a.isZero() || bits == 0)
      return a;
    if (a.neg)
      return bitNot(shr(bitNot(a), bits));
    size_t wsh = (size_t)(bits >> 5), bsh = (size_t)(bits & 31);
    if (wsh >= a.d.size())
      return VmBigInt{};
    VmBigInt r;
    size_t n = a.d.size() - wsh;
    r.d.assign(n, 0);
    for (size_t i = 0; i < n; i++) {
      uint32_t lo = a.d[wsh + i] >> bsh;
      uint32_t hi = (bsh && wsh + i + 1 < a.d.size()) ? (a.d[wsh + i + 1] << (32 - bsh)) : 0;
      r.d[i] = lo | hi;
    }
    r.norm();
    return r;
  }

  // Conversions
  static VmBigInt fromI64(int64_t x) {
    VmBigInt b;
    if (x == 0)
      return b;
    uint64_t u = x < 0 ? (0ULL - (uint64_t)x) : (uint64_t)x;
    b.neg = x < 0;
    b.d.push_back((uint32_t)u);
    if (u >> 32)
      b.d.push_back((uint32_t)(u >> 32));
    return b;
  }

  static VmBigInt fromU64(uint64_t u) {
    VmBigInt b;
    if (!u)
      return b;
    b.d.push_back((uint32_t)u);
    if (u >> 32)
      b.d.push_back((uint32_t)(u >> 32));
    return b;
  }

  int64_t toI64() const {
    if (d.empty())
      return 0;
    uint64_t mag = d[0];
    if (d.size() >= 2)
      mag |= (uint64_t)d[1] << 32;
    return neg ? (int64_t)(0ULL - mag) : (int64_t)mag;
  }

  double toDouble() const {
    if (d.empty())
      return 0.0;
    size_t n = d.size();
    size_t topBits = 32 - (size_t)__builtin_clz(d.back());
    size_t totalBits = (n - 1) * 32 + topBits;
    if (totalBits > 1024)
      return neg ? -INFINITY : INFINITY;
    if (totalBits <= 53) {
      uint64_t v = d[0] | (n > 1 ? ((uint64_t)d[1] << 32) : 0ULL);
      return neg ? -(double)v : (double)v;
    }
    auto getBit = [&](size_t bi) -> uint32_t {
      return (d[bi >> 5] >> (bi & 31)) & 1u;
    };
    size_t shift = totalBits - 53;
    uint64_t sig = 0;
    for (size_t i = 0; i < 53; i++)
      sig = (sig << 1) | getBit(totalBits - 1 - i);
    uint32_t roundBit = getBit(shift - 1);
    bool sticky = false;
    size_t stickyTop = shift - 1;
    size_t fullLimbs = stickyTop >> 5;
    for (size_t i = 0; i < fullLimbs && !sticky; i++)
      sticky = d[i] != 0;
    if (!sticky && (stickyTop & 31))
      sticky = (d[fullLimbs] & ((1u << (stickyTop & 31)) - 1u)) != 0;
    if (roundBit && (sticky || (sig & 1ULL))) {
      sig++;
      if (sig == (1ULL << 53)) {
        sig >>= 1;
        shift++;
      }
    }
    if (shift > 971)
      return neg ? -INFINITY : INFINITY;
    double res = std::ldexp((double)sig, (int)shift);
    return neg ? -res : res;
  }

  static int cmpDouble(const VmBigInt& a, double v) {
    if (std::isinf(v))
      return v > 0 ? -1 : 1;
    if (v == 0.0)
      return a.isZero() ? 0 : (a.neg ? -1 : 1);
    bool vneg = v < 0;
    if (a.neg != vneg)
      return a.neg ? -1 : 1;
    double av = std::fabs(v);
    double fl = std::floor(av);
    int exp = 0;
    double mant = std::frexp(fl, &exp);
    VmBigInt df;
    if (fl > 0.0) {
      uint64_t m53 = (uint64_t)std::ldexp(mant, 53);
      df = fromU64(m53);
      if (exp > 53)
        df = shl(df, (uint64_t)(exp - 53));
      else if (exp < 53)
        df = shr(df, (uint64_t)(53 - exp));
    }
    int c = cmpMag(a.d, df.d);
    if (c == 0 && av != fl)
      c = -1;
    return vneg ? -c : c;
  }

  // radix == 0: auto-detect 0x/0b/0o prefix, trim ASCII whitespace, allow '_' separators, empty -> 0.
  // radix in [2, 36]: strict radix parse (optional +/- sign, at least one digit).
  static VmBigInt fromStr(std::string_view sv, int radix = 10, bool* ok = nullptr) {
    VmBigInt out;
    auto fail = [&]() {
      if (ok)
        *ok = false;
      return VmBigInt{};
    };
    if (ok)
      *ok = true;
    size_t b = 0, e = sv.size();
    bool autoMode = (radix == 0);
    if (autoMode) {
      while (b < e && (unsigned char)sv[b] <= ' ')
        b++;
      while (e > b && (unsigned char)sv[e - 1] <= ' ')
        e--;
      if (b == e)
        return out;
    } else if (radix < 2 || radix > 36 || b == e) {
      return fail();
    }
    bool negSign = false;
    if (sv[b] == '+' || sv[b] == '-') {
      negSign = (sv[b] == '-');
      b++;
    }
    if (b == e)
      return fail();
    uint32_t base = autoMode ? 10u : (uint32_t)radix;
    const bool hasSign = b > 0 && (sv[b - 1] == '+' || sv[b - 1] == '-');
    if (autoMode && !hasSign && b + 1 < e && sv[b] == '0') {
      char p = sv[b + 1];
      if (p == 'x' || p == 'X') {
        base = 16;
        b += 2;
      } else if (p == 'b' || p == 'B') {
        base = 2;
        b += 2;
      } else if (p == 'o' || p == 'O') {
        base = 8;
        b += 2;
      }
    }
    if (b == e)
      return fail();
    bool anyDigit = false;
    for (size_t i = b; i < e; i++) {
      char c = sv[i];
      if (autoMode && c == '_')
        continue;
      uint32_t dig = (c >= '0' && c <= '9')   ? (uint32_t)(c - '0')
                     : (c >= 'a' && c <= 'z') ? (uint32_t)(c - 'a' + 10)
                     : (c >= 'A' && c <= 'Z') ? (uint32_t)(c - 'A' + 10)
                                              : 99u;
      if (dig >= base)
        return fail();
      anyDigit = true;
      uint64_t carry = dig;
      for (uint32_t& lm : out.d) {
        uint64_t v = (uint64_t)lm * base + carry;
        lm = (uint32_t)v;
        carry = v >> 32;
      }
      if (carry)
        out.d.push_back((uint32_t)carry);
    }
    if (!anyDigit)
      return fail();
    out.neg = negSign;
    out.norm();
    return out;
  }

  std::string toStr(int radix = 10) const {
    if (radix < 2 || radix > 36)
      radix = 10;
    if (isZero())
      return "0";
    static constexpr char kDigits[] = "0123456789abcdefghijklmnopqrstuvwxyz";
    std::vector<uint32_t> tmp = d;
    std::string out;
    while (!tmp.empty()) {
      uint32_t rem = divModU32(tmp, (uint32_t)radix);
      out.push_back(kDigits[rem]);
    }
    if (neg)
      out.push_back('-');
    std::reverse(out.begin(), out.end());
    return out;
  }
};
