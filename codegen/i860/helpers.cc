// rivr - i860 runtime helpers: division and square root, which the i860
// lacks, correctly rounded from IEEE multiplications and additions, and the
// integer division from them
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Newton-Raphson iterations give a quotient or root within a few units in
// the last place, a step with the exact remainder (Dekker's product,
// "A floating-point technique for extending the available precision",
// 1971, with Veltkamp's splitting) one within (0.5 + e) units (Markstein,
// "Computation of elementary functions on the IBM RISC System/6000", 1990),
// whose exact remainder (representable for faithful results, Boldo and
// Daumas 2003) picks the correctly rounded neighbour: a quotient is never
// a midpoint, a root's remainder and the midpoint's are multiples of ulp^2.
// Subnormal quotients round their 53-bit quotient once more at 2^-1074,
// a tie by the remainder's sign. Single precision through double rounds
// once (Figueroa, "When is double rounding innocuous?", 1995).
namespace i860 {

const char* i860Helpers = R"RIVR(
// p + the result is a * b exactly, for p = a * b rounded (Ogita, Rump and Oishi's TwoProduct)
fn f64 __i860_prodErr(f64 a, f64 b, f64 p) {
    f64 ca = 134217729.0 * a;
    f64 ah = ca - (ca - a);
    f64 al = a - ah;
    f64 cb = 134217729.0 * b;
    f64 bh = cb - (cb - b);
    f64 bl = b - bh;
    al * bl - (((p - ah * bh) - al * bh) - ah * bl)
}
// a - q * b, exact for q within an ulp of a / b, near it otherwise
fn f64 __i860_rem(f64 a, f64 q, f64 b) {
    f64 p = q * b;
    (a - p) - __i860_prodErr(q, b, p)
}
fn f64 __i860_nan() {
    f64 inf = bitcast(0x7ff0_0000_0000_0000 as u64);
    inf - inf
}

fn f64 __rv_fdiv(f64 a, f64 b) {
    u64 ua = bitcast(a);
    u64 ub = bitcast(b);
    u64 sign = (ua ^ ub) & 0x8000_0000_0000_0000;
    u64 inf = 0x7ff0_0000_0000_0000;
    i64 ea = (ua >> 52 & 0x7ff) as i64;
    i64 eb = (ub >> 52 & 0x7ff) as i64;
    // NaNs, infinities and zeros
    if a != a || b != b { return a + b; }
    if ea == 0x7ff || eb == 0x7ff || ua << 1 == 0 || ub << 1 == 0 {
        bool ia = ea == 0x7ff;
        bool za = ua << 1 == 0;
        if (ia && eb == 0x7ff) || (za && ub << 1 == 0) { return __i860_nan(); }
        u64 r = if ia || ub << 1 == 0 { sign | inf } else { sign };
        return bitcast(r);
    }
    if ea == 0 { ua = bitcast(a * 18014398509481984.0); ea = (ua >> 52 & 0x7ff) as i64 - 54; }
    if eb == 0 { ub = bitcast(b * 18014398509481984.0); eb = (ub >> 52 & 0x7ff) as i64 - 54; }
    // the significands in [1, 2): 1 / y from 24/17 - 8/17 y, then Newton-Raphson
    u64 m52 = 0x000f_ffff_ffff_ffff;
    u64 one = 0x3ff0_0000_0000_0000;
    f64 x = bitcast((ua & m52) | one);
    f64 y = bitcast((ub & m52) | one);
    f64 z = 1.411764705882353 - 0.47058823529411764 * y;
    z = z + z * (1.0 - y * z);
    z = z + z * (1.0 - y * z);
    z = z + z * (1.0 - y * z);
    z = z + z * (1.0 - y * z);
    f64 q = x * z;
    q = q + __i860_rem(x, q, y) * z;
    f64 r = __i860_rem(x, q, y);
    u64 uq = bitcast(q);
    if r > 0.0 {
        f64 n = bitcast(uq + 1);
        if r > y * ((n - q) * 0.5) { uq += 1; r = -1.0; }
    } else if r < 0.0 {
        f64 p = bitcast(uq - 1);
        if -r > y * ((q - p) * 0.5) { uq -= 1; r = 1.0; }
    }
    i64 e = ea - eb;
    i64 t = e + (uq >> 52) as i64 - 1023;
    if t > 1023 { return bitcast(sign | inf); }
    if t >= -1022 { return bitcast(sign | (uq + ((e as u64) << 52))); }
    if t < -1076 { return bitcast(sign); }
    // subnormal: q * 2^(e + 1074) to an integer, ties by the true quotient
    f64 m = bitcast(uq + (((e + 1074) as u64) << 52));
    f64 big = 4503599627370496.0;
    f64 k = (m + big) - big;
    if k - m == 0.5 && r < 0.0 { k -= 1.0; }
    else if m - k == 0.5 && r > 0.0 { k += 1.0; }
    u64 uk = bitcast(k + big);
    bitcast(sign | (uk - 0x4330_0000_0000_0000))
}

fn f32 __rv_fdivf(f32 a, f32 b) { (a as f64 / b as f64) as f32 }

fn f64 __rv_sqrt(f64 x) {
    u64 ux = bitcast(x);
    if ux << 1 == 0 { return x; }
    if x != x { return x + x; }
    if ux >> 63 != 0 { return __i860_nan(); }
    i64 e = (ux >> 52 & 0x7ff) as i64;
    if e == 0x7ff { return x; }
    if e == 0 { ux = bitcast(x * 18014398509481984.0); e = (ux >> 52 & 0x7ff) as i64 - 54; }
    // x = m * 2^(2k), m in [1, 4): 1 / sqrt(m) from the magic constant, then Newton-Raphson
    i64 k = (e - 1023) >> 1;
    f64 m = bitcast((ux & 0x000f_ffff_ffff_ffff) | ((e - 2 * k) as u64) << 52);
    u64 um = bitcast(m);
    f64 y = bitcast(0x5fe6_eb50_c7b5_37a9 - (um >> 1));
    y = y * (1.5 - 0.5 * m * y * y);
    y = y * (1.5 - 0.5 * m * y * y);
    y = y * (1.5 - 0.5 * m * y * y);
    y = y * (1.5 - 0.5 * m * y * y);
    f64 s = m * y;
    s = s + 0.5 * y * __i860_rem(m, s, s);
    f64 r = __i860_rem(m, s, s);
    u64 us = bitcast(s);
    if r > 0.0 {
        f64 n = bitcast(us + 1);
        if r > s * (n - s) { us += 1; }
    } else if r < 0.0 {
        f64 p = bitcast(us - 1);
        if r <= -(s * (s - p)) { us -= 1; }
    }
    bitcast(us + ((k as u64) << 52))
}

fn f32 __rv_sqrtf(f32 x) { sqrt(x as f64) as f32 }

// 1 / b within 6% from the exponent and leading bits, by Newton-Raphson to
// 53 bits; the quotient raised by 2^-40 reaches an integer one and stays
// below the next, at least 2^-32 of it away
fn u32 __udivsi3(u32 a, u32 b) {
    if b == 0 { return 0xffff_ffff; }
    f64 x = a as f64;
    f64 y = b as f64;
    u64 uy = bitcast(y);
    f64 z = bitcast(((0x7fde_6239 - (uy >> 32) as u32) as u64) << 32);
    z = z + z * (1.0 - y * z);
    z = z + z * (1.0 - y * z);
    z = z + z * (1.0 - y * z);
    f64 q = x * z;
    q = q + z * (x - q * y);
    (q * 1.0000000000009095) as u32
}
fn u32 __umodsi3(u32 a, u32 b) { a - __udivsi3(a, b) * b }
fn i32 __divsi3(i32 a, i32 b) {
    u32 ua = a as u32;
    if a < 0 { ua = 0 - ua; }
    u32 ub = b as u32;
    if b < 0 { ub = 0 - ub; }
    u32 q = __udivsi3(ua, ub);
    if (a < 0) != (b < 0) { q = 0 - q; }
    q as i32
}
fn i32 __modsi3(i32 a, i32 b) {
    u32 ua = a as u32;
    if a < 0 { ua = 0 - ua; }
    u32 ub = b as u32;
    if b < 0 { ub = 0 - ub; }
    u32 r = ua - __udivsi3(ua, ub) * ub;
    if a < 0 { r = 0 - r; }
    r as i32
}
)RIVR";

}  // namespace i860
