// rivr - floating-point constants in the targets' formats, whatever the host's
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "real.h"

namespace {

// a natural number, the low 32 bits first, no leading zero words
struct Big {
  Vec<u32> w;
  Big() {}
  Big(const Big& b) { *this = b; }
  Big& operator=(const Big& b) {
    w.clear();
    for (u32 x : b.w)
      w.push(x);
    return *this;
  }
  Big(u64 hi, u64 lo) {
    for (u64 x : {lo, hi})
      for (u32 k = 0; k < 2; k++)
        w.push((u32)(x >> (32 * k)));
    trim();
  }
  void trim() {
    while (w.n && !w.back())
      w.pop();
  }
  u32 bits() const { return w.n ? 32 * w.n - __builtin_clz(w[w.n - 1]) : 0; }
  // this * m + a
  void mulAdd(u32 m, u32 a) {
    u64 c = a;
    for (u32& x : w) {
      c += (u64)x * m;
      x = (u32)c;
      c >>= 32;
    }
    if (c)
      w.push((u32)c);
  }
  void shl(u32 n) {
    if (!w.n || !n)
      return;
    u32 k = n / 32, s = n % 32, old = w.n;
    w.resize(old + k + 1);
    for (u32 j = old + k + 1; j-- > 0;) {
      u64 x = (u64)(j >= k && j - k < old ? w[j - k] : 0) << 32 | (j > k && j - k - 1 < old ? w[j - k - 1] : 0);
      w[j] = (u32)(x << s >> 32);
    }
    trim();
  }
  int cmp(const Big& b) const {
    if (w.n != b.w.n)
      return w.n < b.w.n ? -1 : 1;
    for (u32 k = w.n; k-- > 0;)
      if (w[k] != b.w[k])
        return w[k] < b.w[k] ? -1 : 1;
    return 0;
  }
  void add(const Big& b) {
    if (w.n < b.w.n)
      w.resize(b.w.n);
    u64 c = 0;
    for (u32 k = 0; k < w.n; k++) {
      c += (u64)w[k] + (k < b.w.n ? b.w[k] : 0);
      w[k] = (u32)c;
      c >>= 32;
    }
    if (c)
      w.push((u32)c);
  }
  // b not above this
  void sub(const Big& b) {
    u64 c = 0;
    for (u32 k = 0; k < w.n; k++) {
      u64 x = (u64)w[k] - (k < b.w.n ? b.w[k] : 0) - c;
      w[k] = (u32)x;
      c = x >> 63;
    }
    trim();
  }
};

// n 2^e, with bits below n if more
Real pack(const Big& n, i32 e, bool more, bool neg) {
  Real r;
  r.neg = neg;
  u32 len = n.bits();
  if (!len)
    return r;
  Big x = n;
  if (len < 128)
    x.shl(128 - len);
  else if (len % 32)
    x.shl(32 - len % 32);
  u32 top = x.w.n - 4;
  for (u32 k = 0; k < top; k++)
    more |= x.w[k] != 0;
  r.kind = Real::Finite;
  r.hi = (u64)x.w[top + 3] << 32 | x.w[top + 2];
  r.lo = (u64)x.w[top + 1] << 32 | x.w[top] | more;
  r.e = e + (i32)len;
  return r;
}

// n / d 2^e
Real quotient(Big n, Big d, i32 e, bool neg) {
  const u32 QBITS = 130;
  i32 s = (i32)(QBITS + d.bits()) - (i32)n.bits();
  if (s > 0)
    n.shl((u32)s);
  else
    d.shl((u32)-s);
  // the quotient below 2^(QBITS + 1), restoring (Knuth, TAOCP 2, 4.3.1)
  Big q, m = d;
  m.shl(QBITS);
  for (u32 k = 0; k <= QBITS; k++) {
    bool one = n.cmp(m) >= 0;
    if (one)
      n.sub(m);
    q.mulAdd(2, one);
    n.shl(1);
  }
  return pack(q, e - s, n.w.n != 0, neg);
}

struct Format {
  u32 prec;
  i32 q;  // the exponent of the least subnormal
  u32 ebits;
};
const Format formats[] = {{11, -24, 5}, {24, -149, 8}, {53, -1074, 11}, {64, -16445, 15}, {64, -16446, 15}, {113, -16494, 15}, {106, -1074, 11}};

// |r| to prec bits, to nearest even, no unit below 2^q: the integer hi:lo in units of 2^q
void roundTo(const Real& r, u32 prec, i32& q, u64& hi, u64& lo) {
  if (r.e - (i32)prec > q)
    q = r.e - (i32)prec;
  i32 keep = r.e - q;
  hi = lo = 0;
  if (keep < 0)
    return;
  u32 drop = 128 - (u32)keep;  // 15 or more
  auto shr = [&](u32 n, u64& h, u64& l) {
    h = n < 64 ? r.hi >> n : 0;
    l = n >= 128 ? 0 : n >= 64 ? r.hi >> (n - 64)
                               : r.lo >> n | r.hi << 1 << (63 - n);
  };
  shr(drop, hi, lo);
  u64 h, l;
  shr(drop - 1, h, l);
  u32 b = drop - 1;
  bool rest = b > 64 ? r.lo || r.hi << (128 - b) : r.lo << (64 - b) % 64;
  if (l & 1 && (rest || lo & 1))
    hi += !++lo;
}

}  // namespace

Real Real::of(u64 v, bool neg) { return pack(Big(0, v), 0, false, neg); }

Real Real::of(double v) {
  u64 b;
  memcpy(&b, &v, sizeof b);
  return decode(RF_64, b, 0);
}

Real Real::operator+(const Real& b) const {
  if (kind == NaN || b.kind == NaN || (kind == Inf && b.kind == Inf && neg != b.neg))
    return special(NaN);
  if (kind == Inf || b.kind == Zero) {
    Real r = *this;
    if (kind == Zero)
      r.neg = neg && b.neg;
    return r;
  }
  if (b.kind == Inf || kind == Zero)
    return b;
  if (e < b.e)
    return b + *this;
  // past FAR only that there is something below matters
  const i32 FAR = 132;
  i32 d = e - b.e;
  Big x(hi, lo), y(b.hi, b.lo);
  if (d > FAR) {
    d = FAR;
    y = Big(0, 1);
  }
  x.shl((u32)d);
  bool n = neg;
  if (neg == b.neg)
    x.add(y);
  else if (x.cmp(y) >= 0)
    x.sub(y);
  else {
    y.sub(x);
    x = y;
    n = b.neg;
  }
  return x.w.n ? pack(x, e - d - 128, false, n) : Real();
}

Real Real::operator*(const Real& b) const {
  bool n = neg != b.neg;
  if (kind == NaN || b.kind == NaN || (kind == Inf && b.kind == Zero) || (kind == Zero && b.kind == Inf))
    return special(NaN);
  if (kind != Finite || b.kind != Finite) {
    Real r = special(kind == Inf || b.kind == Inf ? Inf : Zero);
    r.neg = n;
    return r;
  }
  Big x(hi, lo), y(b.hi, b.lo), p;
  for (u32 k = y.w.n; k-- > 0;) {
    p.shl(32);
    Big t = x;
    t.mulAdd(y.w[k], 0);
    t.trim();
    p.add(t);
  }
  return pack(p, e + b.e - 256, false, n);
}

Real Real::operator/(const Real& b) const {
  bool n = neg != b.neg;
  if (kind == NaN || b.kind == NaN || (kind == b.kind && kind != Finite))
    return special(NaN);
  if (kind != Finite || b.kind != Finite) {
    Real r = special(kind == Inf || b.kind == Zero ? Inf : Zero);
    r.neg = n;
    return r;
  }
  return quotient(Big(hi, lo), Big(b.hi, b.lo), e - b.e, n);
}

int Real::cmp(const Real& b) const {
  if (kind == NaN || b.kind == NaN)
    return 2;
  auto sgn = [](const Real& r) { return r.kind == Zero ? 0 : r.neg ? -1
                                                                   : 1; };
  int s = sgn(*this);
  if (s != sgn(b))
    return s < sgn(b) ? -1 : 1;
  if (!s)
    return 0;
  int m = kind != b.kind ? (kind == Inf ? 1 : -1) : kind == Inf ? 0
                                                : e != b.e      ? (e < b.e ? -1 : 1)
                                                : hi != b.hi    ? (hi < b.hi ? -1 : 1)
                                                : lo != b.lo    ? (lo < b.lo ? -1 : 1)
                                                                : 0;
  return m * s;
}

u64 Real::trunc() const {
  if (kind != Finite || e <= 0 || e >= 192)
    return 0;
  u64 v = e <= 64 ? hi >> (64 - e) : e < 128 ? hi << (e - 64) | lo >> (128 - e)
                                             : lo << (e - 128);
  return neg ? 0 - v : v;
}

Real Real::parse(const char* s) {
  bool hex = s[0] == '0' && (s[1] | 32) == 'x', dot = false;
  if (hex)
    s += 2;
  // the halfway points of all formats have fewer digits than these words hold:
  // of the digits past them only matters whether one is not 0
  const u32 WORDS = 1250;
  Big n;
  i32 exp = 0, step = hex ? 4 : 1;
  bool more = false;
  for (;; s++) {
    u32 c = (u8)*s, d = c - '0' < 10 ? c - '0' : hex && (c | 32) - 'a' < 6 ? (c | 32) - 'a' + 10
                                                                           : 16;
    if (c == '.' && !dot)
      dot = true;
    else if (d == 16)
      break;
    else if (n.w.n > WORDS) {
      more |= d != 0;
      exp += dot ? 0 : step;
    } else {
      n.mulAdd(hex ? 16 : 10, d);
      exp -= dot ? step : 0;
    }
  }
  if (more) {
    n.mulAdd(hex ? 16 : 10, 1);
    exp -= step;
  }
  if ((*s | 32) == (hex ? 'p' : 'e')) {
    const char* p = s + 1;
    bool neg = *p == '-';
    p += *p == '-' || *p == '+';
    if ((u32)*p - '0' < 10) {
      i32 v = 0;
      for (; (u32)*p - '0' < 10; p++)
        v = v < 1000000 ? 10 * v + (*p - '0') : v;
      exp += neg ? -v : v;
    }
  }
  if (hex || !n.w.n)
    return pack(n, exp, false, false);
  // no format's numbers reach 10^5000 or below 10^-5000
  const i32 LIMIT = 5000;
  i32 mag = exp + (i32)((u64)n.bits() * 30103 / 100000);
  if (mag > LIMIT)
    return special(Inf);
  if (mag < -LIMIT)
    return Real();
  Big t(0, 1);
  for (i32 k = exp < 0 ? -exp : exp; k > 0; k--)
    (exp < 0 ? t : n).mulAdd(k >= 9 ? (k -= 8, 1000000000) : 10, 0);
  return exp < 0 ? quotient(n, t, 0, false) : pack(n, 0, false, false);
}

Real Real::decode(RealFmt f, u64 bits, u64 high) {
  if (f == RF_IBM)  // (-0 + 0 is 0)
    return high << 1 ? decode(RF_64, bits, 0) + decode(RF_64, high, 0) : decode(RF_64, bits, 0);
  const Format& F = formats[f];
  bool ext = f == RF_X87 || f == RF_M68K;
  u32 at = ext ? 0 : F.prec - 1, emax = (1u << F.ebits) - 1;  // the exponent's place
  u64 top = at >= 64 || ext ? high : bits;
  u32 s = at % 64;
  u32 ex = (u32)(top >> s) & emax;
  bool neg = top >> (s + F.ebits) & 1;
  Big m = ext ? Big(0, bits) : at >= 64 ? Big(high & ((1ull << s) - 1), bits)
                                        : Big(0, bits & ((1ull << s) - 1));
  if (ex == emax) {
    bool frac = ext ? bits << 1 : m.w.n;
    Real r = special(frac ? NaN : Inf);
    r.neg = neg;
    return r;
  }
  if (!ext && ex) {
    Big one(0, 1);
    one.shl(at);
    m.add(one);
  }
  return pack(m, F.q + (i32)(ex && f != RF_M68K ? ex - 1 : ex), false, neg);
}

u64 Real::encode(RealFmt f, u64& high) const {
  high = 0;
  const Format& F = formats[f];
  if (f == RF_IBM) {
    if (kind != Finite)
      return encode(RF_64, high);
    // to 106 bits, their nearest double and the rest, which is exact
    i32 q = F.q;
    u64 h, l, x;
    roundTo(*this, F.prec, q, h, l);
    Real r = pack(Big(h, l), q, false, neg);
    u64 first = r.encode(RF_64, x);
    Real d = decode(RF_64, first, 0);
    if (d.kind == Finite)
      high = (r - d).encode(RF_64, x);
    return first;
  }
  bool ext = f == RF_X87 || f == RF_M68K;
  u32 at = ext ? 0 : F.prec - 1, emax = (1u << F.ebits) - 1;
  u64 h = 0, l = 0, ex = 0;
  if (kind == Finite) {
    i32 q = F.q;
    roundTo(*this, F.prec, q, h, l);
    ex = (u64)(q - F.q);
    if (ext) {
      if (h) {  // rounded up to 2^64
        h = 0;
        l = 1ull << 63;
        ex++;
      }
      ex += l >> 63 && f == RF_X87;
    }
  }
  if (kind == NaN)
    (at >= 64 ? h : l) = ext ? 3ull << 62 : 1ull << ((at - 1) % 64);
  if (kind == Inf && ext)
    l = 1ull << 63;
  if (kind == Inf || kind == NaN)
    ex = emax;
  // the leading bit of a normal number's significand adds one to its exponent
  u64 sign = (u64)neg << F.ebits;
  if (ext) {
    if (ex >= emax && kind == Finite) {
      ex = emax;
      l = 1ull << 63;
    }
    high = sign | ex;
    return l;
  }
  u32 s = at % 64;
  u64& t = at >= 64 ? h : l;
  if (kind == Finite && ex + (t >> s) >= emax) {
    h = l = 0;
    ex = emax;
  }
  t += (sign | ex) << s;
  high = h;
  return l;
}
