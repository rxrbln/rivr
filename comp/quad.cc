// rivr - long double of 128 bits, IEEE 754 binary128, on pairs of 64-bit integers
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// A value is its low and its high half: the sign, 15 bits of exponent and
// the top 48 of the 112 fraction bits. Legalization (legalize.cc) splits the
// values and calls these functions. PowerPC's format, the sum of two doubles, at the end.

const char* preludeQuad = R"RIVR(
// h:l shifted right by n > 0, the last bit set if any bit beyond is
fn u64, u64 __rv_qshr(u64 l, u64 h, u32 n) {
    if n >= 128 { return ((l | h) != 0) as u64, 0; }
    if n >= 64 {
        u32 k = n - 64;
        u64 below = if (k != 0) h << (64 - k) else 0;
        return h >> k | ((l | below) != 0) as u64, 0;
    }
    return l >> n | h << (64 - n) | ((l << (64 - n)) != 0) as u64, h >> n;
}

// a significand of 113 bits with three more below and its exponent, 1 for
// subnormal numbers, rounded to nearest even
fn u64, u64 __rv_qround(u64 s, i64 e, u64 l, u64 h) {
    u64 r = l >> 3 | h << 61, t = h >> 3, g = l & 7;
    if g > 4 || (g == 4 && (r & 1) != 0) {
        r += 1;
        t += (r == 0) as u64;
    }
    if e - 1 + (t >> 48) as i64 >= 0x7fff { return 0, s | 0x7fff_0000_0000_0000; }
    return r, s | (t + ((e - 1) as u64 << 48));
}

// a finite number other than zero: its significand with the top bit at 48 of
// the high half, its exponent
fn u64, u64, i64 __rv_qunpack(u64 l, u64 h) {
    i64 e = (h >> 48 & 0x7fff) as i64;
    u64 m = h & 0xffff_ffff_ffff;
    if e != 0 { return l, m | 0x1_0000_0000_0000, e; }
    if m == 0 {
        u32 n = clz(l) as u32;
        if n < 15 { return l << (n + 49), l >> (15 - n), -(n as i64) - 48; }
        return 0, l << (n - 15), -(n as i64) - 48;
    }
    u32 n = clz(m) as u32 - 15;
    return l << n, m << n | l >> (64 - n), 1 - n as i64;
}

fn u64, u64 __rv_qadd(u64 al, u64 ah, u64 bl, u64 bh) {
    u64 am = ah & 0x7fff_ffff_ffff_ffff, bm = bh & 0x7fff_ffff_ffff_ffff;
    if am < bm || (am == bm && al < bl) {
        u64 t = ah;
        ah = bh;
        bh = t;
        t = al;
        al = bl;
        bl = t;
        t = am;
        am = bm;
        bm = t;
    }
    u64 s = ah & 0x8000_0000_0000_0000;
    bool sub = (ah ^ bh) >> 63 != 0;
    i64 e = (am >> 48) as i64, eb = (bm >> 48) as i64;
    if e == 0x7fff {
        if am << 16 != 0 || al != 0 { return al, ah | 0x8000_0000_0000; }
        if eb == 0x7fff && sub { return 0, 0x7fff_8000_0000_0000; }
        return al, ah;
    }
    u64 h = am & 0xffff_ffff_ffff, k = bm & 0xffff_ffff_ffff;
    if e != 0 { h |= 0x1_0000_0000_0000; } else { e = 1; }
    if eb != 0 { k |= 0x1_0000_0000_0000; } else { eb = 1; }
    h = h << 3 | al >> 61;
    k = k << 3 | bl >> 61;
    u64 l = al << 3, j = bl << 3;
    if e != eb { j, k = __rv_qshr(j, k, (e - eb) as u32); }
    if !sub {
        l += j;
        h += k + (l < j) as u64;
        if h >> 52 != 0 {
            l = l >> 1 | h << 63 | (l & 1);
            h >>= 1;
            e += 1;
        }
        return __rv_qround(s, e, l, h);
    }
    h -= k + (l < j) as u64;
    l -= j;
    if (h | l) == 0 { return 0, 0; }
    i64 n = (if (h != 0) clz(h) as i64 else 64 + clz(l) as i64) - 12;
    if n >= e { n = e - 1; }
    if n > 0 {
        e -= n;
        if n >= 64 {
            h = l << (n - 64);
            l = 0;
        } else {
            h = h << n | l >> (64 - n);
            l <<= n;
        }
    }
    __rv_qround(s, e, l, h)
}
fn u64, u64 __rv_qsub(u64 al, u64 ah, u64 bl, u64 bh) return __rv_qadd(al, ah, bl, bh ^ 0x8000_0000_0000_0000);

// a significand and its exponent, which may be below the least
fn u64, u64 __rv_qpack(u64 s, i64 e, u64 l, u64 h) {
    if e <= 0 {
        l, h = __rv_qshr(l, h, if (e < -127) 128 else (1 - e) as u32);
        e = 1;
    }
    __rv_qround(s, e, l, h)
}

fn u64, u64 __rv_qmul(u64 al, u64 ah, u64 bl, u64 bh) {
    u64 s = (ah ^ bh) & 0x8000_0000_0000_0000;
    u64 am = ah & 0x7fff_ffff_ffff_ffff, bm = bh & 0x7fff_ffff_ffff_ffff;
    if am >= 0x7fff_0000_0000_0000 || bm >= 0x7fff_0000_0000_0000 {
        if am > 0x7fff_0000_0000_0000 || (am == 0x7fff_0000_0000_0000 && al != 0) { return al, ah | 0x8000_0000_0000; }
        if bm > 0x7fff_0000_0000_0000 || (bm == 0x7fff_0000_0000_0000 && bl != 0) { return bl, bh | 0x8000_0000_0000; }
        if (am | al) == 0 || (bm | bl) == 0 { return 0, 0x7fff_8000_0000_0000; }
        return 0, s | 0x7fff_0000_0000_0000;
    }
    if (am | al) == 0 || (bm | bl) == 0 { return 0, s; }
    u64 xl, xh, yl, yh;
    i64 ea, eb;
    xl, xh, ea = __rv_qunpack(al, am);
    yl, yh, eb = __rv_qunpack(bl, bm);
    // 113 by 113 bits, the second with 15 zeros below: the top at bit 240 or 239
    yh = yh << 15 | yl >> 49;
    yl <<= 15;
    u64 p0 = xl * yl, p1 = umulh(xl, yl), p2 = umulh(xl, yh), p3 = xh * yh;
    u64 t = xl * yh;
    p1 += t;
    p2 += (p1 < t) as u64;
    t = xh * yl;
    p1 += t;
    u64 c = (p1 < t) as u64;
    t = umulh(xh, yl);
    p2 += t;
    u64 h = umulh(xh, yh) + (p2 < t) as u64;
    p2 += c;
    h += (p2 < c) as u64;
    p2 += p3;
    h += (p2 < p3) as u64;
    // three bits more than 113
    i64 e = ea + eb - 16382;
    u32 n = 3;
    if h >> 48 == 0 {
        n = 4;
        e -= 1;
    }
    __rv_qpack(s, e, p2 << n | p1 >> (64 - n) | ((p1 << n | p0) != 0) as u64, h << n | p2 >> (64 - n))
}

// quotient digits of 32 bits, each estimated from the divisor's top 32 bits
// and at most two too large (Knuth, TAOCP vol. 2, 4.3.1, algorithm D)
fn u64, u64 __rv_qdiv(u64 al, u64 ah, u64 bl, u64 bh) {
    u64 s = (ah ^ bh) & 0x8000_0000_0000_0000;
    u64 am = ah & 0x7fff_ffff_ffff_ffff, bm = bh & 0x7fff_ffff_ffff_ffff;
    if am >= 0x7fff_0000_0000_0000 || bm >= 0x7fff_0000_0000_0000 {
        if am > 0x7fff_0000_0000_0000 || (am == 0x7fff_0000_0000_0000 && al != 0) { return al, ah | 0x8000_0000_0000; }
        if bm > 0x7fff_0000_0000_0000 || (bm == 0x7fff_0000_0000_0000 && bl != 0) { return bl, bh | 0x8000_0000_0000; }
        if bm < 0x7fff_0000_0000_0000 { return 0, s | 0x7fff_0000_0000_0000; }
        if am < 0x7fff_0000_0000_0000 { return 0, s; }
        return 0, 0x7fff_8000_0000_0000;
    }
    if (bm | bl) == 0 {
        if (am | al) == 0 { return 0, 0x7fff_8000_0000_0000; }
        return 0, s | 0x7fff_0000_0000_0000;
    }
    if (am | al) == 0 { return 0, s; }
    u64 l, h, yl, yh;
    i64 e, eb;
    l, h, e = __rv_qunpack(al, am);
    yl, yh, eb = __rv_qunpack(bl, bm);
    e += 16383 - eb;
    if h < yh || (h == yh && l < yl) {
        h = h << 1 | l >> 63;
        l <<= 1;
        e -= 1;
    }
    h -= yh + (l < yl) as u64;
    l -= yl;
    [4]u64 q;
    u64 d = (yh << 15 | yl >> 49) >> 32;
    for (u32 k = 0; k < 4; k += 1) {
        u64 x = (h << 15 | l >> 49) / d;
        u64 t = x * yl;
        h = (h << 32 | l >> 32) - (umulh(x, yl) + x * yh);
        l <<= 32;
        h -= (l < t) as u64;
        l -= t;
        while (h as i64) < 0 {
            x -= 1;
            l += yl;
            h += yh + (l < yl) as u64;
        }
        q[k] = x;
    }
    u64 x = q[0] << 32 | q[1], r = q[2] << 32 | q[3];
    __rv_qpack(s, e, x << 51 | r >> 13 | ((r << 51 | h | l) != 0) as u64, x >> 13 | 0x8_0000_0000_0000)
}

// 0 less, 1 equal, 2 greater, 3 unordered
fn isize __rv_qcmp(u64 al, u64 ah, u64 bl, u64 bh) {
    u64 am = ah & 0x7fff_ffff_ffff_ffff, bm = bh & 0x7fff_ffff_ffff_ffff;
    if am + (al != 0) as u64 > 0x7fff_0000_0000_0000 || bm + (bl != 0) as u64 > 0x7fff_0000_0000_0000 { return 3; }
    if (am | al | bm | bl) == 0 { return 1; }
    if ah == bh && al == bl { return 1; }
    if (ah ^ bh) >> 63 != 0 { return if (ah >> 63 != 0) 0 else 2; }
    bool lt = ah < bh || (ah == bh && al < bl);
    if (lt != (ah >> 63 != 0)) 0 else 2
}

fn u64, u64 __rv_f64_to_q(f64 x) {
    u64 b = bitcast(x);
    u64 s = b & 0x8000_0000_0000_0000, m = b & 0xf_ffff_ffff_ffff, e = b >> 52 & 0x7ff;
    if e == 0x7ff { return m << 60, s | 0x7fff_0000_0000_0000 | (if (m != 0) 0x8000_0000_0000 else 0) | m >> 4; }
    if e == 0 {
        if m == 0 { return 0, s; }
        u64 n = clz(m) as u64 - 11;
        m = m << n & 0xf_ffff_ffff_ffff;
        e = 1 - n;
    }
    return m << 60, s | (e + 15360) << 48 | m >> 4;
}

// to a float of p bits below its leading one, the exponent's bias smaller by
// d and at most m: its bits without the sign
fn u64 __rv_qnarrow(u64 l, u64 h, u32 p, i64 d, i64 m) {
    i64 e = (h >> 48 & 0x7fff) as i64;
    u64 f = h & 0xffff_ffff_ffff;
    if e == 0x7fff {
        u64 nan = if ((f | l) != 0) (f << 16 | l >> 48) >> (64 - p) | 1 as u64 << (p - 1) else 0;
        return (m as u64) << p | nan;
    }
    // the leading one at bit 62, two or more bits below the result's
    u64 x = (f | 0x1_0000_0000_0000) << 14 | l >> 50 | ((l << 14) != 0) as u64;
    if e == 0 { return 0; }
    e -= d;
    if e <= 0 {
        u32 n = if (e < -62) 63 else (1 - e) as u32;
        x = x >> n | ((x << (64 - n)) != 0) as u64;
        e = 1;
    }
    u32 k = 62 - p;
    u64 r = x >> k, g = x << (64 - k);
    if g > 0x8000_0000_0000_0000 || (g == 0x8000_0000_0000_0000 && (r & 1) != 0) { r += 1; }
    r += ((e - 1) as u64) << p;
    if e > m || r >> p >= m as u64 { return (m as u64) << p; }
    r
}
fn f64 __rv_q_to_f64(u64 l, u64 h) return bitcast(__rv_qnarrow(l, h, 52, 15360, 0x7ff) | (h & 0x8000_0000_0000_0000));
fn f32 __rv_q_to_f32(u64 l, u64 h) return bitcast((__rv_qnarrow(l, h, 23, 16256, 0xff) | h >> 63 << 31) as u32);

fn u64, u64 __rv_u64_to_q(u64 x) {
    if x == 0 { return 0, 0; }
    u64 n = clz(x) as u64;
    x <<= n;
    return x << 49, (16383 + 62 - n << 48) + (x >> 15);
}
fn u64, u64 __rv_i64_to_q(i64 x) {
    u64 l, h;
    l, h = __rv_u64_to_q(if (x < 0) 0 - x as u64 else x as u64);
    return l, h | x as u64 & 0x8000_0000_0000_0000;
}

// the integer part of a magnitude below 2^64
fn u64 __rv_qint(u64 l, u64 h) {
    u64 e = h >> 48 & 0x7fff;
    if e < 16383 { return 0; }
    ((h | 0x1_0000_0000_0000) << 15 | l >> 49) >> (16383 + 63 - e)
}
fn u64 __rv_q_to_u64(u64 l, u64 h) {
    if h >> 63 != 0 { return 0; }
    if h >= 0x403f_0000_0000_0000 { return 0xffff_ffff_ffff_ffff; }
    __rv_qint(l, h)
}
fn i64 __rv_q_to_i64(u64 l, u64 h) {
    bool neg = h >> 63 != 0;
    if (h & 0x7fff_ffff_ffff_ffff) >= 0x403e_0000_0000_0000 { return if (neg) -0x7fff_ffff_ffff_ffff - 1 else 0x7fff_ffff_ffff_ffff; }
    i64 x = __rv_qint(l, h) as i64;
    if (neg) -x else x
}
)RIVR";

// M. Joldes, J.-M. Muller, V. Popescu, "Tight and rigorous error bounds for basic building blocks of
// double-word arithmetic", ACM TOMS 44(2), 2017: algorithms 6, 12 and 17. The high double is
// the value rounded; the low one of an infinity or a NaN is 0.
const char* preludeDoubles = R"RIVR(
fn bool __rv_qlast(f64 x) return !(x - x == 0.0) || x == 0.0;
// s + e where |s| >= |e|
fn f64, f64 __rv_qsum(f64 s, f64 e) {
    f64 r = s + e;
    if !(r - r == 0.0) { return r, 0.0; }
    return r, e - (r - s);
}
fn f64, f64 __rv_qadd(f64 ah, f64 al, f64 bh, f64 bl) {
    f64 s = ah + bh, t = al + bl;
    if !(s - s == 0.0) { return s, 0.0; }
    f64 b = s - ah;
    f64 e = (ah - (s - b)) + (bh - b);
    b = t - al;
    f64 f = (al - (t - b)) + (bl - b);
    e += t;
    f64 h = s + e;
    e = (e - (h - s)) + f;
    if h + e == 0.0 { return if (s == 0.0) s else 0.0, 0.0; }
    __rv_qsum(h, e)
}
fn f64, f64 __rv_qsub(f64 ah, f64 al, f64 bh, f64 bl) return __rv_qadd(ah, al, -bh, -bl);
fn f64, f64 __rv_qmul(f64 ah, f64 al, f64 bh, f64 bl) {
    f64 p = ah * bh;
    if __rv_qlast(p) { return p, 0.0; }
    __rv_qsum(p, fma(ah, bh, -p) + fma(al, bh, fma(ah, bl, al * bl)))
}
fn f64, f64 __rv_qdiv(f64 ah, f64 al, f64 bh, f64 bl) {
    f64 q = ah / bh;
    if __rv_qlast(q) { return q, 0.0; }
    f64 h, l, p = bh * q;
    h, l = __rv_qsum(p, fma(bl, q, fma(bh, q, -p)));
    __rv_qsum(q, ((ah - h) + (al - l)) / bh)
}
// 0 less, 1 equal, 2 greater, 3 unordered
fn isize __rv_qcmp(f64 ah, f64 al, f64 bh, f64 bl) {
    if ah < bh { return 0; }
    if ah > bh { return 2; }
    if ah != bh { return 3; }
    if (al < bl) 0 else if (al > bl) 2 else 1
}
fn f64, f64 __rv_qabs(f64 h, f64 l) return abs(h), if (h < 0.0) -l else l;
fn f64, f64 __rv_qmin(f64 ah, f64 al, f64 bh, f64 bl, isize mode) {
    isize c = __rv_qcmp(ah, al, bh, bl);
    if mode == 0 {
        if c == 0 { return ah, al; }
        return bh, bl;
    }
    if c == 0 { return ah, al; }
    if c == 2 { return bh, bl; }
    if c == 3 {
        bool an = ah != ah;
        if (mode == 2) == an { return ah, al; }
        return bh, bl;
    }
    u64 ab = bitcast(ah);
    if ab >> 63 != 0 { return ah, al; }
    return bh, bl;
}
fn f64, f64 __rv_qmax(f64 ah, f64 al, f64 bh, f64 bl, isize mode) {
    isize c = __rv_qcmp(ah, al, bh, bl);
    if mode == 0 {
        if c == 2 { return ah, al; }
        return bh, bl;
    }
    if c == 2 { return ah, al; }
    if c == 0 { return bh, bl; }
    if c == 3 {
        bool an = ah != ah;
        if (mode == 2) == an { return ah, al; }
        return bh, bl;
    }
    u64 ab = bitcast(ah);
    if ab >> 63 == 0 { return ah, al; }
    return bh, bl;
}
// the high double made odd where the low one is not 0: rounded once
fn f32 __rv_q_to_f32(f64 h, f64 l) {
    u64 b = bitcast(h);
    if l != 0.0 && (b & 1) == 0 { b = if ((l < 0.0) == (h < 0.0)) b | 1 else b - 1; }
    f64 x = bitcast(b);
    x as f32
}
fn f64, f64 __rv_u64_to_q(u64 x) return __rv_qsum((x >> 32) as u32 as f64 * 4294967296.0, x as u32 as f64);
fn f64, f64 __rv_i64_to_q(i64 x) return __rv_qsum((x >> 32) as i32 as f64 * 4294967296.0, x as u32 as f64);
// the integer part of a magnitude up to 2^64
fn u64 __rv_qint(f64 h, f64 l) {
    u64 x = if (h >= 9223372036854775808.0) (h - 9223372036854775808.0) as u64 + 0x8000_0000_0000_0000 else h as u64;
    if h < 4503599627370496.0 && x as f64 != h { return x; }
    i64 t = l as i64;
    x + t as u64 - (t as f64 > l) as u64
}
fn u64 __rv_q_to_u64(f64 h, f64 l) {
    if !(h > 0.0) { return 0; }
    if h > 18446744073709551616.0 || (h == 18446744073709551616.0 && l >= 0.0) { return 0xffff_ffff_ffff_ffff; }
    __rv_qint(h, l)
}
fn i64 __rv_q_to_i64(f64 h, f64 l) {
    bool neg = h < 0.0;
    if neg {
        l = -l;
        h = -h;
    }
    if !(h < 9223372036854775808.0 || (h == 9223372036854775808.0 && l < 0.0)) { return if (neg) -0x7fff_ffff_ffff_ffff - 1 else 0x7fff_ffff_ffff_ffff; }
    i64 x = __rv_qint(h, l) as i64;
    if (neg) -x else x
}
)RIVR";
