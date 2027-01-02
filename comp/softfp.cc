// rivr - generic IEEE 754 soft-float lowering for targets without an FPU, or
// with one of single precision only (Target::softDouble: f64 alone)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "fold.h"

// the operations that are the same for either type: $U its bits, $M those of
// the mantissa, $X the largest exponent, $F the names' suffix
static const char* const ops = R"RIVR(
fn $U __rv_round$W($U s, i32 e, $U sig) {
    $U grs = sig & 7, m = sig >> 3;
    if grs > 4 || (grs == 4 && (m & 1) != 0) {
        m += 1;
        if e == 0 && m == $ONE << $M { e = 1; }
        else if m == $ONE << ($M + 1) { m >>= 1; e += 1; }
    }
    if e >= $X { return s | $INF; }
    s | ((e as $U) << $M) | (m & $FRAC)
}

fn $U __rv_fadd$F($U a, $U b) {
    $U sa = a & $SIGN, sb = b & $SIGN;
    u32 ea = ((a >> $M) & $X) as u32, eb = ((b >> $M) & $X) as u32;
    $U ma = a & $FRAC, mb = b & $FRAC;
    if ea == $X || eb == $X {
        if (ea == $X && ma != 0) || (eb == $X && mb != 0) { return $NAN; }
        if ea == $X && eb == $X { return if sa != sb { $NAN } else { a }; }
        return if ea == $X { a } else { b };
    }
    if ea != 0 { ma |= $ONE << $M; } else { ea = 1; }
    if eb != 0 { mb |= $ONE << $M; } else { eb = 1; }
    if ea < eb || (ea == eb && ma < mb) {
        $U ts = sa; sa = sb; sb = ts;
        u32 te = ea; ea = eb; eb = te;
        $U tm = ma; ma = mb; mb = tm;
    }
    $U fa = ma << 3, fb = mb << 3;
    u32 diff = ea - eb;
    if diff >= $M + 4 { fb = if fb != 0 { 1 } else { 0 }; }
    else if diff > 0 {
        $U st = if (fb & (($ONE << diff) - 1)) != 0 { 1 } else { 0 };
        fb = (fb >> diff) | st;
    }
    if sa == sb { fa += fb; }
    else {
        fa -= fb;
        if fa == 0 { return 0; }
    }
    i32 e = ea as i32;
    if fa >= $ONE << ($M + 4) {
        fa = (fa >> 1) | (fa & 1);
        e += 1;
    } else {
        while fa < $ONE << ($M + 3) && e > 1 {
            fa <<= 1;
            e -= 1;
        }
        if e == 1 && fa < $ONE << ($M + 3) { e = 0; }
    }
    __rv_round$W(sa, e, fa)
}

fn $U __rv_fsub$F($U a, $U b) { __rv_fadd$F(a, b ^ $SIGN) }

fn $U __rv_fdiv$F($U a, $U b) {
    $U s = (a ^ b) & $SIGN;
    i32 ea = ((a >> $M) & $X) as i32, eb = ((b >> $M) & $X) as i32;
    $U ma = a & $FRAC, mb = b & $FRAC;
    if ea == $X || eb == $X {
        if (ea == $X && ma != 0) || (eb == $X && mb != 0) { return $NAN; }
        if ea == $X && eb == $X { return $NAN; }
        return if ea == $X { s | $INF } else { s };
    }
    if eb == 0 && mb == 0 { return if ea == 0 && ma == 0 { $NAN } else { s | $INF }; }
    if ea == 0 && ma == 0 { return s; }
    $U lead = $ONE << $M;
    if ea != 0 { ma |= lead; } else { ea = 1; while (ma & lead) == 0 { ma <<= 1; ea -= 1; } }
    if eb != 0 { mb |= lead; } else { eb = 1; while (mb & lead) == 0 { mb <<= 1; eb -= 1; } }
    i32 e = ea - eb + $X / 2;
    if ma < mb { ma <<= 1; e -= 1; }
    $U q = 0, rem = ma;
    for (u32 k = 0; k < $M + 3; k += 1) {
        q <<= 1;
        if rem >= mb {
            rem -= mb;
            q |= 1;
        }
        rem <<= 1;
    }
    $U sig = (q << 1) | (if rem != 0 { 1 } else { 0 });
    if e <= 0 {
        i32 sub = 1 - e;
        if sub >= $M + 6 { return s; }
        u32 sh = sub as u32;
        $U st = if (sig & (($ONE << sh) - 1)) != 0 { 1 } else { 0 };
        sig = (sig >> sh) | st;
        e = 0;
    }
    __rv_round$W(s, e, sig)
}

fn u32 __rv_fcmp$F($U a, $U b) {
    if (a & ($INF | $FRAC)) > $INF || (b & ($INF | $FRAC)) > $INF { return 3; }
    if ((a | b) << 1) == 0 || a == b { return 1; }
    $U sa = a & $SIGN, sb = b & $SIGN;
    if sa != sb { return if sa != 0 { 0 } else { 2 }; }
    if sa != 0 { return if a > b { 0 } else { 2 }; }
    if a < b { 0 } else { 2 }
}
)RIVR";

static const char* const rest = R"RIVR(
fn u32 __rv_fmulf(u32 a, u32 b) {
    u32 s = (a ^ b) & 0x80000000;
    i32 ea = ((a >> 23) & 0xff) as i32, eb = ((b >> 23) & 0xff) as i32;
    u32 ma = a & 0x7fffff, mb = b & 0x7fffff;
    if ea == 255 || eb == 255 {
        if (ea == 255 && ma != 0) || (eb == 255 && mb != 0) { return 0x7fc00000; }
        if (ea == 0 && ma == 0) || (eb == 0 && mb == 0) { return 0x7fc00000; }
        return s | 0x7f800000;
    }
    if (ea == 0 && ma == 0) || (eb == 0 && mb == 0) { return s; }
    if ea != 0 { ma |= 0x800000; } else { ea = 1; while (ma & 0x800000) == 0 { ma <<= 1; ea -= 1; } }
    if eb != 0 { mb |= 0x800000; } else { eb = 1; while (mb & 0x800000) == 0 { mb <<= 1; eb -= 1; } }
    i32 e = ea + eb - 127;
    u64 p = (ma as u64) * (mb as u64);
    if (p >> 47) != 0 {
        e += 1;
        p = (p >> 1) | (p & 1);
    }
    u32 sh = 20;
    if e <= 0 {
        i32 sub = 1 - e;
        if sub >= 30 { return s; }
        sh += sub as u32;
        e = 0;
    }
    u64 mask = (1 as u64 << sh) - 1;
    u32 sig = ((p >> sh) as u32) | (if (p & mask) != 0 { 1 } else { 0 });
    __rv_round32(s, e, sig)
}

fn u64 __rv_fmul(u64 a, u64 b) {
    u64 s = (a ^ b) & 0x8000_0000_0000_0000;
    i32 ea = ((a >> 52) & 0x7ff) as i32, eb = ((b >> 52) & 0x7ff) as i32;
    u64 ma = a & 0x000f_ffff_ffff_ffff, mb = b & 0x000f_ffff_ffff_ffff;
    if ea == 2047 || eb == 2047 {
        if (ea == 2047 && ma != 0) || (eb == 2047 && mb != 0) { return 0x7ff8_0000_0000_0000; }
        if (ea == 0 && ma == 0) || (eb == 0 && mb == 0) { return 0x7ff8_0000_0000_0000; }
        return s | 0x7ff0_0000_0000_0000;
    }
    if (ea == 0 && ma == 0) || (eb == 0 && mb == 0) { return s; }
    if ea != 0 { ma |= 0x0010_0000_0000_0000; } else { ea = 1; while (ma & 0x0010_0000_0000_0000) == 0 { ma <<= 1; ea -= 1; } }
    if eb != 0 { mb |= 0x0010_0000_0000_0000; } else { eb = 1; while (mb & 0x0010_0000_0000_0000) == 0 { mb <<= 1; eb -= 1; } }
    i32 e = ea + eb - 1023;
    // 53x53 -> 106-bit product as hi:lo (each 64-bit)
    u64 al = ma & 0xffffffff, ah = ma >> 32;
    u64 bl = mb & 0xffffffff, bh = mb >> 32;
    u64 p0 = al * bl, p1 = al * bh, p2 = ah * bl, p3 = ah * bh;
    u64 mid = (p0 >> 32) + (p1 & 0xffffffff) + (p2 & 0xffffffff);
    u64 lo = (p0 & 0xffffffff) | (mid << 32);
    u64 hi = p3 + (p1 >> 32) + (p2 >> 32) + (mid >> 32);
    // bit 104 or 105 is set (hi bit 40 or 41)
    if (hi >> 41) != 0 {
        e += 1;
        lo = (lo >> 1) | (hi << 63) | (lo & 1);
        hi >>= 1;
    }
    // shift right by 49 so bit 104 lands at bit 55 (53 bits + 3 grs)
    u64 sig = (hi << 15) | (lo >> 49) | (if (lo & ((1 as u64 << 49) - 1)) != 0 { 1 } else { 0 });
    if e <= 0 {
        i32 sub = 1 - e;
        if sub >= 58 { return s; }
        u32 sh = sub as u32;
        u64 st = if (sig & ((1 as u64 << sh) - 1)) != 0 { 1 } else { 0 };
        sig = (sig >> sh) | st;
        e = 0;
    }
    __rv_round64(s, e, sig)
}

fn u64 __rv_f32_to_f64(u32 a) {
    u64 s = ((a >> 31) as u64) << 63;
    u32 e = (a >> 23) & 0xff;
    u32 m = a & 0x7fffff;
    if e == 0xff {
        if m != 0 { return 0x7ff8_0000_0000_0000; }
        return s | 0x7ff0_0000_0000_0000;
    }
    if e == 0 {
        if m == 0 { return s; }
        i32 exp = 1023 - 126;
        while (m & 0x800000) == 0 { m <<= 1; exp -= 1; }
        return s | ((exp as u64) << 52) | (((m & 0x7fffff) as u64) << 29);
    }
    s | (((e + 896) as u64) << 52) | ((m as u64) << 29)
}

fn u32 __rv_f64_to_f32(u64 a) {
    u32 s = ((a >> 32) as u32) & 0x80000000;
    i32 e = ((a >> 52) & 0x7ff) as i32;
    u64 m = a & 0x000f_ffff_ffff_ffff;
    if e == 2047 {
        if m != 0 { return 0x7fc00000; }
        return s | 0x7f800000;
    }
    if e == 0 { return s; }
    i32 ne = e - 896;
    u64 full = m | 0x0010_0000_0000_0000;
    u32 sig = ((full >> 26) as u32) | (if (full & ((1 as u64 << 26) - 1)) != 0 { 1 } else { 0 });
    if ne <= 0 {
        i32 sub = 1 - ne;
        if sub >= 28 { return s; }
        u32 sh = sub as u32;
        u32 st = if (sig & ((1 << sh) - 1)) != 0 { 1 } else { 0 };
        sig = (sig >> sh) | st;
        ne = 0;
    }
    __rv_round32(s, ne, sig)
}

fn i32 __rv_f32_to_i32(u32 a) {
    i32 e = ((a >> 23) & 0xff) as i32 - 127;
    if e < 0 { return 0; }
    u32 m = (a & 0x7fffff) | 0x800000;
    if e >= 31 { return if (a >> 31) != 0 { -2147483647 - 1 } else { 2147483647 }; }
    u32 v = if e >= 23 { m << ((e - 23) as u32) } else { m >> ((23 - e) as u32) };
    if (a >> 31) != 0 { -(v as i32) } else { v as i32 }
}

fn u32 __rv_f32_to_u32(u32 a) {
    if (a >> 31) != 0 { return 0; }
    i32 e = ((a >> 23) & 0xff) as i32 - 127;
    if e < 0 { return 0; }
    if e >= 32 { return 0xffffffff; }
    u32 m = (a & 0x7fffff) | 0x800000;
    if e >= 23 { m << ((e - 23) as u32) } else { m >> ((23 - e) as u32) }
}

fn i32 __rv_f64_to_i32(u64 a) {
    i32 e = ((a >> 52) & 0x7ff) as i32 - 1023;
    if e < 0 { return 0; }
    if e >= 31 { return if (a >> 63) != 0 { -2147483647 - 1 } else { 2147483647 }; }
    u64 m = (a & 0x000f_ffff_ffff_ffff) | 0x0010_0000_0000_0000;
    u32 v = (m >> ((52 - e) as u32)) as u32;
    if (a >> 63) != 0 { -(v as i32) } else { v as i32 }
}

fn u32 __rv_f64_to_u32(u64 a) {
    if (a >> 63) != 0 { return 0; }
    i32 e = ((a >> 52) & 0x7ff) as i32 - 1023;
    if e < 0 { return 0; }
    if e >= 32 { return 0xffffffff; }
    u64 m = (a & 0x000f_ffff_ffff_ffff) | 0x0010_0000_0000_0000;
    (m >> ((52 - e) as u32)) as u32
}

fn u32 __rv_u32_to_f32(u32 a) {
    if a == 0 { return 0; }
    i32 e = 127 + 31;
    u32 x = a;
    while (x & 0x80000000) == 0 { x <<= 1; e -= 1; }
    // bit 31 is leading 1; shift right by 5 to put at bit 26 with sticky
    u32 sig = (x >> 5) | (if (x & 0x1f) != 0 { 1 } else { 0 });
    __rv_round32(0, e, sig)
}

fn u32 __rv_i32_to_f32(i32 a) {
    if a == 0 { return 0; }
    if a < 0 { return 0x80000000 | __rv_u32_to_f32(0 - (a as u32)); }
    __rv_u32_to_f32(a as u32)
}

fn u64 __rv_u32_to_f64(u32 a) {
    if a == 0 { return 0; }
    i32 e = 1023 + 31;
    u32 x = a;
    while (x & 0x80000000) == 0 { x <<= 1; e -= 1; }
    ((e as u64) << 52) | (((x & 0x7fffffff) as u64) << 21)
}

fn u64 __rv_i32_to_f64(i32 a) {
    if a == 0 { return 0; }
    if a < 0 { return 0x8000_0000_0000_0000 | __rv_u32_to_f64(0 - (a as u32)); }
    __rv_u32_to_f64(a as u32)
}
)RIVR";

static const char* const words64 = R"RIVR(
fn u64 __floatundidf(u64 a) {
    if a == 0 { return 0; }
    u32 z = clz(a) as u32;
    i32 e = 1023 + 63 - (z as i32);
    u64 x = a << z;
    u64 sig = (x >> 8) | (if (x & 0xff) != 0 { 1 } else { 0 });
    __rv_round64(0, e, sig)
}

fn u64 __floatdidf(i64 a) {
    if a == 0 { return 0; }
    if a < 0 { return 0x8000_0000_0000_0000 | __floatundidf(0 - (a as u64)); }
    __floatundidf(a as u64)
}

fn u32 __floatundisf(u64 a) {
    if a == 0 { return 0; }
    u32 z = clz(a) as u32;
    i32 e = 127 + 63 - (z as i32);
    u64 x = a << z;
    u32 sig = ((x >> 37) as u32) | (if (x & 0x1f_ffff_ffff) != 0 { 1 } else { 0 });
    __rv_round32(0, e, sig)
}

fn u32 __floatdisf(i64 a) {
    if a == 0 { return 0; }
    if a < 0 { return 0x80000000 | __floatundisf(0 - (a as u64)); }
    __floatundisf(a as u64)
}

fn u64 __fixunsdfdi(u64 a) {
    if (a >> 63) != 0 { return 0; }
    i32 e = ((a >> 52) & 0x7ff) as i32 - 1023;
    if e < 0 { return 0; }
    if e >= 64 { return 0xffff_ffff_ffff_ffff; }
    u64 m = (a & 0x000f_ffff_ffff_ffff) | 0x0010_0000_0000_0000;
    if e >= 52 { m << ((e - 52) as u32) } else { m >> ((52 - e) as u32) }
}

fn i64 __fixdfdi(u64 a) {
    u64 s = a >> 63;
    i32 e = ((a >> 52) & 0x7ff) as i32 - 1023;
    if e < 0 { return 0; }
    if e >= 63 { return if s != 0 { -9223372036854775807 - 1 } else { 9223372036854775807 }; }
    u64 m = (a & 0x000f_ffff_ffff_ffff) | 0x0010_0000_0000_0000;
    u64 r = if e >= 52 { m << ((e - 52) as u32) } else { m >> ((52 - e) as u32) };
    if s != 0 { (0 - r) as i64 } else { r as i64 }
}

fn u64 __fixunssfdi(u32 a) { __fixunsdfdi(__rv_f32_to_f64(a)) }
fn i64 __fixsfdi(u32 a) { __fixdfdi(__rv_f32_to_f64(a)) }
)RIVR";

void preludeSoftFloat(StrBuf& o, bool w64) {
  static const char* const names[] = {"$ONE", "$SIGN", "$FRAC", "$INF", "$NAN", "$U", "$W", "$M", "$X", "$F"};
  static const char* const types[][countof(names)] = {
      {"(1 as u32)", "0x80000000", "0x7fffff", "0x7f800000", "0x7fc00000", "u32", "32", "23", "255", "f"},
      {"(1 as u64)", "0x8000_0000_0000_0000", "0x000f_ffff_ffff_ffff", "0x7ff0_0000_0000_0000", "0x7ff8_0000_0000_0000", "u64", "64", "52",
       "2047", ""}};
  for (auto& type : types)
    for (std::string_view t = ops; !t.empty();) {
      size_t at = std::min(t.find('$'), t.size());
      o.put(svSub(t, 0, at));
      t.remove_prefix(at);
      for (u32 k = 0; k < countof(names); k++)
        if (std::string_view n = names[k]; svSub(t, 0, n.size()) == n) {
          o.put(type[k]);
          t.remove_prefix(n.size());
          break;
        }
    }
  o.put(rest);
  if (w64)
    o.put(words64);
}

namespace {

struct SoftFP : Rewriter {
  Vec<u8> arg0Orig;
  bool only64;

  SoftFP(IRModule& m, IRFunc* fn, bool doubles) : Rewriter(m, fn), only64(doubles) {}

  bool soft(u8 ty) const { return only64 ? ty == IT_F64 : isFloatTy(ty); }
  RIVR_NOINLINE u8 intTy(u8 ty) const {
    if (!soft(ty))
      return ty;
    if (ty == IT_F32)
      return M.wordBits >= 32 ? (u8)IT_W : (u8)IT_I32;
    if (ty == IT_F64)
      return M.wordBits == 64 ? (u8)IT_W : (u8)IT_I64;
    return ty;
  }

  RIVR_NOINLINE Inst* fcmp(bool is32, Inst* a, Inst* b) {
    u8 rt = M.wordBits == 16 ? (u8)IT_I32 : (u8)IT_W;
    Inst* c = call(is32 ? "__rv_fcmpf" : "__rv_fcmp", rt, a, b);
    return M.wordBits == 16 ? mk(Op::Trunc64, IT_W, c) : c;
  }

  Inst* lower(Inst* i) {
    Inst* a = i->args.n ? i->args[0] : nullptr;
    Inst* b = i->args.n > 1 ? i->args[1] : nullptr;
    u8 wt = intTy(i->ty);
    if (only64 && i->ty != IT_F64 && (!a || arg0Orig[i->id] != IT_F64))
      return nullptr;
    switch (i->op) {
    case Op::Const:
      if (soft(i->ty)) {
        i->ty = wt;
        i->imm = canonTy(i->imm, wt, M.wordBits);
      }
      return nullptr;
    case Op::Bitcast:
      if (M.wordBits == 64 && (i->ty == IT_F32 || arg0Orig[i->id] == IT_F32)) {
        Inst* z = mk(Op::ZExt, IT_W, a);
        z->imm = 32;
        return z;
      }
      return a;
    case Op::FNeg:
      return mk(Op::Xor, wt, a, konst(wt, i->ty == IT_F32 ? (i64)0x80000000u : (i64)0x8000000000000000ull));
    case Op::FAbs:
      return mk(Op::And, wt, a, konst(wt, i->ty == IT_F32 ? (i64)0x7fffffffu : (i64)0x7fffffffffffffffull));
    case Op::FAdd:
      return call(i->ty == IT_F32 ? "__rv_faddf" : "__rv_fadd", wt, a, b);
    case Op::FSub:
      return call(i->ty == IT_F32 ? "__rv_fsubf" : "__rv_fsub", wt, a, b);
    case Op::FMul:
      return call(i->ty == IT_F32 ? "__rv_fmulf" : "__rv_fmul", wt, a, b);
    case Op::FDiv: return call(floatHelper(i), wt, a, b);
    case Op::FSqrt:
    case Op::FRound: return call(floatHelper(i), wt, a);
    case Op::FMA: return call(floatHelper(i), wt, a, b, i->args[2]);
    case Op::FMin:
    case Op::FMax: {
      bool isMin = i->op == Op::FMin;
      Inst* c = fcmp(i->ty == IT_F32, a, b);
      if (i->imm == FMM_ORD) {
        Inst* cond = mk(Op::Eq, IT_W, c, konst(IT_W, isMin ? 0 : 2));
        Inst* sel = mk(Op::Select, wt, cond, a);
        addArg(sel, b);
        return sel;
      }
      bool propNan = i->imm == FMM_IEEE;
      Inst* aNan = mk(Op::Eq, IT_W, fcmp(i->ty == IT_F32, a, a), konst(IT_W, 3));
      Inst* nanRes = mk(Op::Select, wt, aNan, propNan ? a : b);
      addArg(nanRes, propNan ? b : a);
      if (propNan)  // made quiet
        nanRes = mk(Op::Or, wt, nanRes, konst(wt, (i64)1 << (i->ty == IT_F32 ? 22 : 51)));
      Inst* eqRes = mk(isMin ? Op::Or : Op::And, wt, a, b);
      Inst* r = mk(Op::Select, wt, mk(Op::Eq, IT_W, c, konst(IT_W, 3)), nanRes);
      addArg(r, eqRes);
      Inst* r2 = mk(Op::Select, wt, mk(Op::Eq, IT_W, c, konst(IT_W, isMin ? 2 : 0)), b);
      addArg(r2, r);
      Inst* r3 = mk(Op::Select, wt, mk(Op::Eq, IT_W, c, konst(IT_W, isMin ? 0 : 2)), a);
      addArg(r3, r2);
      return r3;
    }
    case Op::FEq:
    case Op::FNe:
    case Op::FLt:
    case Op::FLe: {
      u8 ot = arg0Orig[i->id];
      Inst* c = fcmp(ot != IT_F64 && ot != IT_I64, a, b);
      if (i->op == Op::FEq)
        return mk(Op::Eq, IT_W, c, konst(IT_W, 1));
      if (i->op == Op::FNe)
        return mk(Op::Ne, IT_W, c, konst(IT_W, 1));
      if (i->op == Op::FLt)
        return mk(Op::Eq, IT_W, c, konst(IT_W, 0));
      return mk(Op::LeU, IT_W, c, konst(IT_W, 1));
    }
    case Op::FConv: {
      // the helpers take and give the bits of an f32
      if (i->ty == IT_F64) {
        if (a->ty == IT_F16)
          a = mk(Op::FConv, IT_F32, a);
        return call("__rv_f32_to_f64", wt, only64 ? mk(Op::Bitcast, IT_W, a) : a);
      }
      Inst* r = call("__rv_f64_to_f32", only64 ? (u8)IT_W : wt, a);
      return only64 ? mk(Op::Bitcast, i->ty, r) : r;
    }
    case Op::FToI: {
      u8 ot = arg0Orig[i->id];
      bool from32 = ot != IT_F64 && ot != IT_I64;
      bool to64 = i->ty == IT_I64 || (M.wordBits == 64 && i->ty == IT_W);
      const char* h = to64 ? (from32 ? (i->sign ? "__fixsfdi" : "__fixunssfdi") : (i->sign ? "__fixdfdi" : "__fixunsdfdi"))
                           : (from32 ? (i->sign ? "__rv_f32_to_i32" : "__rv_f32_to_u32")
                                     : (i->sign ? "__rv_f64_to_i32" : "__rv_f64_to_u32"));
      if (!to64 && M.wordBits == 16 && i->ty == IT_W)
        return mk(Op::Trunc64, IT_W, call(h, IT_I32, a));
      return call(h, i->ty, a);
    }
    case Op::IToF: {
      u8 ot = arg0Orig[i->id];
      bool to32 = i->ty == IT_F32;
      bool from64 = ot == IT_I64 || (M.wordBits == 64 && ot == IT_W);
      const char* h = from64 ? (to32 ? (i->sign ? "__floatdisf" : "__floatundisf") : (i->sign ? "__floatdidf" : "__floatundidf"))
                             : (to32 ? (i->sign ? "__rv_i32_to_f32" : "__rv_u32_to_f32")
                                     : (i->sign ? "__rv_i32_to_f64" : "__rv_u32_to_f64"));
      if (!from64 && M.wordBits == 16 && ot == IT_W) {
        Inst* e = mk(Op::Ext64, IT_I32, a);
        e->sign = i->sign;
        a = e;
      }
      return call(h, wt, a);
    }
    default:
      if (soft(i->ty))
        i->ty = wt;
      return nullptr;
    }
  }

  // f64 alone: the convention has none in float registers
  RIVR_NOINLINE void signature(CallSig& s) {
    for (ArgLoc& l : s.locs)
      l.fp &= only64;
    for (ArgLoc& l : s.rets)
      l.fp &= only64;
    for (u8& t : s.retTy)
      t = intTy(t);
  }

  void run() {
    arg0Orig.resize(f->nextId);
    for (Block* b : f->blocks)
      for (Inst* i : b->insts)
        if (!i->dead && i->id < arg0Orig.n && i->args.n)
          arg0Orig[i->id] = i->args[0]->ty;
    f->retTy = intTy(f->retTy);
    for (u8& t : f->paramTy)
      t = intTy(t);
    signature(f->abi);
    for (Block* b : f->blocks) {
      cur = b;
      out.clear();
      for (Inst* i : b->insts) {
        if (i->dead)
          continue;
        loc = i->loc;
        Inst* r = lower(i);
        if (!r) {
          out.push(i);
          continue;
        }
        replaceAllUses(i, r);
        dead.push(i);
      }
      place();
    }
    sweep();
    irCleanup(f);
  }
};

}  // namespace

void lowerSoftFloat(IRModule& m, IRFunc* f, bool doubles) {
  SoftFP s(m, f, doubles);
  s.run();
}

void softFloatSigs(IRModule& m, bool doubles) {
  SoftFP s(m, nullptr, doubles);
  for (CallSig& c : m.sigs)
    s.signature(c);
  for (IRFunc* f : m.funcs)
    if (!f->blocks.n) {
      f->retTy = s.intTy(f->retTy);
      for (u8& t : f->paramTy)
        t = s.intTy(t);
      s.signature(f->abi);
    }
}
