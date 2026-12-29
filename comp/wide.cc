// rivr - C's __int128, runtime support in rivr: division and conversions to floating point
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Values are their low and high 64 bits. Quotient digits of 32 bits, each
// estimated from the divisor's top 32 bits and at most two too large (Knuth,
// TAOCP vol. 2, 4.3.1, algorithm D); a divisor above 64 bits takes its top 64
// for an estimate at most one too large (Warren, "Hacker's Delight", 2nd
// edition, 9-5).

const char* preludeDiv21 = R"RIVR(
// the digit and the remainder of u:next by d, u < d, d's top bit set
inline fn u64, u64 __rv_tidigit(u64 u, u64 next, u64 d) {
    u64 q = u / (d >> 32), r = (u % (d >> 32)) << 32 | next, p = q * (d & 0xffff_ffff);
    if (r < p) {
        q -= 1;
        r += d;
        if (r >= d && r < p) {
            q -= 1;
            r += d;
        }
    }
    return q, r - p;
}

// h:l by d, h < d, d's top bit set
fn u64, u64 __rv_tidiv21(u64 h, u64 l, u64 d) {
    u64 q1, q0, r;
    q1, r = __rv_tidigit(h, l >> 32, d);
    q0, r = __rv_tidigit(r, l & 0xffff_ffff, d);
    return q1 << 32 | q0, r;
}
)RIVR";

const char* preludeWide = R"RIVR(
// the low 64 bits, *h the high ones, of the quotient or (op & 1) the
// remainder; op & 2: signed
fn u64 __rv_divti(*u64 h, u64 nl, u64 nh, u64 dl, u64 dh, u32 op) {
    bool neg = op & 2 != 0 && nh as i64 < 0;
    if (neg) {
        nh = 0 - nh - (nl != 0) as u64;
        nl = 0 - nl;
    }
    if (op & 2 != 0 && dh as i64 < 0) {
        dh = 0 - dh - (dl != 0) as u64;
        dl = 0 - dl;
        neg = neg != (op & 1 == 0);
    }
    u64 ql = 0, qh = 0;
    if (dh == 0) {
        if (nh >= dl) {
            qh = nh / dl;
            nh = nh % dl;
        }
        if (nh == 0) {
            ql = nl / dl;
            nl = nl % dl;
        } else {
            u32 s = clz(dl) as u32;
            ql, nl = __rv_tidiv21(nh << s | (nl >> 1) >> (63 - s), nl << s, dl << s);
            nl >>= s;
            nh = 0;
        }
    } else if (nh > dh || (nh == dh && nl >= dl)) {
        u32 s = clz(dh) as u32;
        u64 t;
        ql, t = __rv_tidiv21(nh >> 1, nh << 63 | nl >> 1, dh << s | (dl >> 1) >> (63 - s));
        ql >>= 63 - s;
        if (ql != 0)
            ql -= 1;
        t = ql * dl;
        nh -= umulh(ql, dl) + ql * dh + (nl < t) as u64;
        nl -= t;
        if (nh > dh || (nh == dh && nl >= dl)) {
            ql += 1;
            nh -= dh + (nl < dl) as u64;
            nl -= dl;
        }
    }
    if (op & 1 == 0) {
        nl = ql;
        nh = qh;
    }
    if (neg) {
        nh = 0 - nh - (nl != 0) as u64;
        nl = 0 - nl;
    }
    *h = nh;
    return nl;
}
)RIVR";

const char* preludeWideFloat = R"RIVR(
// the top 64 bits, the last one set if any below is, and the count of those below
fn u64, u32 __rv_titop(u64 l, u64 h) {
    if (h == 0)
        return l, 0;
    u32 s = clz(h) as u32;
    return h << s | (l >> 1) >> (63 - s) | (l << s != 0) as u64, 64 - s;
}

fn f64 __rv_ti_to_f64(u64 l, u64 h, u32 sign) {
    if (sign != 0 && h as i64 < 0)
        return -__rv_ti_to_f64(0 - l, 0 - h - (l != 0) as u64, 0);
    u64 m;
    u32 e;
    m, e = __rv_titop(l, h);
    f64 scale = bitcast((1023 + e) as u64 << 52);
    return m as f64 * scale;
}

fn f32 __rv_ti_to_f32(u64 l, u64 h, u32 sign) {
    if (sign != 0 && h as i64 < 0)
        return -__rv_ti_to_f32(0 - l, 0 - h - (l != 0) as u64, 0);
    u64 m;
    u32 e;
    m, e = __rv_titop(l, h);
    f32 scale = bitcast((127 + e) << 23);
    return m as f32 * scale;
}
)RIVR";
