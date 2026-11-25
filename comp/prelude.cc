// rivr - builtin runtime support in rivr, compiled into programs for 32-bit targets
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// 64-bit division and int/float conversions for targets whose words are
// 32 bits, called by legalization; the names follow libgcc. Functions not
// reachable from main are not emitted.
#include "util.h"
#include <string>

const char* prelude32 = R"RIVR(
fn u64 __udivmoddi4(u64 n, u64 d, *u64 rem) {
    if (d == 0) { *rem = n; return 0xffff_ffff_ffff_ffff; }
    if (n >> 32 == 0 && d >> 32 == 0) {
        u32 a = n as u32;
        u32 b = d as u32;
        *rem = (a % b) as u64;
        return (a / b) as u64;
    }
    u64 q = 0;
    u64 r = 0;
    i32 i = 63;
    while (i >= 0) {
        r = r << 1 | n >> i as u64 & 1;
        if (r >= d) { r -= d; q |= 1 << i as u64; }
        i -= 1;
    }
    *rem = r;
    return q;
}

fn u64 __udivdi3(u64 a, u64 b) { u64 r = 0; return __udivmoddi4(a, b, &r); }
fn u64 __umoddi3(u64 a, u64 b) { u64 r = 0; __udivmoddi4(a, b, &r); return r; }

fn i64 __divdi3(i64 a, i64 b) {
    u64 ua = a as u64;
    if (a < 0) ua = 0 - ua;
    u64 ub = b as u64;
    if (b < 0) ub = 0 - ub;
    u64 r = 0;
    u64 q = __udivmoddi4(ua, ub, &r);
    if ((a < 0) != (b < 0)) q = 0 - q;
    return q as i64;
}

fn i64 __moddi3(i64 a, i64 b) {
    u64 ua = a as u64;
    if (a < 0) ua = 0 - ua;
    u64 ub = b as u64;
    if (b < 0) ub = 0 - ub;
    u64 r = 0;
    __udivmoddi4(ua, ub, &r);
    if (a < 0) r = 0 - r;
    return r as i64;
}

// both halves convert exactly, the sum rounds once
fn f64 __floatundidf(u64 x) return ((x >> 32) as u32) as f64 * 4294967296.0 + (x as u32) as f64;

fn f64 __floatdidf(i64 x) {
    if (x < 0) return -__floatundidf(0 - x as u64);
    return __floatundidf(x as u64);
}

// above 2^53 the dropped bits are kept as sticky bit, so f32 rounds once
fn f32 __floatundisf(u64 x) {
    if (x >> 53 != 0) return (__floatundidf(x >> 11 | (x & 0x7ff != 0) as u64) * 2048.0) as f32;
    return __floatundidf(x) as f32;
}

fn f32 __floatdisf(i64 x) {
    if (x < 0) return -__floatundisf(0 - x as u64);
    return __floatundisf(x as u64);
}

fn u32 __fixunsdfsi(f64 x) {
    if (x >= 2147483648.0) return (x - 2147483648.0) as i32 as u32 | 0x8000_0000;
    return x as i32 as u32;
}

fn u32 __fixunssfsi(f32 x) return __fixunsdfsi(x as f64);

fn u64 __fixunsdfdi(f64 x) {
    if (x < 4294967296.0) return __fixunsdfsi(x) as u64;
    u32 hi = __fixunsdfsi(x / 4294967296.0);
    return (hi as u64) << 32 | __fixunsdfsi(x - hi as f64 * 4294967296.0) as u64;
}

fn i64 __fixdfdi(f64 x) {
    if (x < 0.0) return 0 - __fixunsdfdi(-x) as i64;
    return __fixunsdfdi(x) as i64;
}

fn i64 __fixsfdi(f32 x) return __fixdfdi(x as f64);
fn u64 __fixunssfdi(f32 x) return __fixunsdfdi(x as f64);
)RIVR";

// word multiplication and division for targets without them, called by the
// generic expansion; $U/$I are the word types, $B its bits, $S the libgcc
// size suffix. Only shifts, additions and compares, no recursion into helpers.
static const char* softMul = R"RIVR(
fn $U __mul$S3($U a, $U b) {
    $U p = 0;
    while b != 0 {
        if (b & 1 != 0) p += a;
        a <<= 1;
        b >>= 1;
    }
    p
}
)RIVR";

static const char* softDiv = R"RIVR(
fn $U __udivmod$S4($U n, $U d, *$U rem) {
    $U q = 0;
    if (d == 0) { *rem = n; return ~q; }
    if (n < d) { *rem = n; return 0; }
    $U r = 0;
    $I i = $B - 1;
    while (i >= 0) {
        r = r << 1 | n >> i & 1;
        if (r >= d) { r -= d; q |= 1 << i; }
        i -= 1;
    }
    *rem = r;
    q
}

fn $U __udiv$S3($U a, $U b) { $U r = 0; __udivmod$S4(a, b, &r) }
fn $U __umod$S3($U a, $U b) { $U r = 0; __udivmod$S4(a, b, &r); r }

fn $I __div$S3($I a, $I b) {
    $U ua = a as $U;
    if (a < 0) ua = 0 - ua;
    $U ub = b as $U;
    if (b < 0) ub = 0 - ub;
    $U r = 0;
    $U q = __udivmod$S4(ua, ub, &r);
    if ((a < 0) != (b < 0)) q = 0 - q;
    q as $I
}

fn $I __mod$S3($I a, $I b) {
    $U ua = a as $U;
    if (a < 0) ua = 0 - ua;
    $U ub = b as $U;
    if (b < 0) ub = 0 - ub;
    $U r = 0;
    __udivmod$S4(ua, ub, &r);
    if (a < 0) r = 0 - r;
    r as $I
}
)RIVR";

static void instantiate(std::string& out, const char* tmpl, bool w64) {
  for (const char* p = tmpl; *p; p++) {
    if (*p != '$') { out += *p; continue; }
    switch (*++p) {
    case 'U': out += w64 ? "u64" : "u32"; break;
    case 'I': out += w64 ? "i64" : "i32"; break;
    case 'B': out += w64 ? "64" : "32"; break;
    case 'S': out += w64 ? "di" : "si"; break;
    default: fatal("internal: bad soft prelude template");
    }
  }
}

std::string preludeSoft(bool w64, bool mul, bool div) {
  std::string s;
  if (mul) instantiate(s, softMul, w64);
  if (div) instantiate(s, softDiv, w64);
  // 64-bit products of 32-bit targets, called by legalization
  if (mul && !w64) instantiate(s, softMul, true);
  return s;
}
