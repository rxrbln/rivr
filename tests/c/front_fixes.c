// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// not-on: bfin i860
// C frontend fixes & lowering optimizations regression test
#include "rt.h"
#include <stdatomic.h>
#include <stdint.h>

#define PASTE_R(a, ...) a##__VA_OPT__(_ok)
#define PASTE_L(...) __VA_OPT__(ok_)##val
#define PASTE_B(a, ...) a##__VA_OPT__(_mid_)##end

static int foo = 10, foo_ok = 20;
static int val = 30, ok_val = 40;
static int xend = 50, x_mid_end = 60;

static int read_vol_ptr(int* volatile p[]) { return *p[0]; }

static int side_cnt = 0;
static int next_order(void) {
  side_cnt++;
  return memory_order_seq_cst;
}
static int next_weak(void) {
  side_cnt += 10;
  return 0;
}

static uint32_t udiv32_pow2(uint32_t a) { return (a / 8u) + (a % 8u) + (a / 0x80000000u) + (a % 0x80000000u); }
static uint64_t udiv64_pow2(uint64_t a) { return (a / 16ull) + (a % 16ull) + (a / (1ull << 63)) + (a % (1ull << 63)); }
static int norm_check(uint8_t* p, uint32_t x, int c) {
  int a = (int)(uint32_t)*p;
  int b = (int)(int8_t)(x & 0x7fu);
  int d = (int)(int8_t)(x & 0xffu);
  int e = (int)(x > 5u);
  int f = c ? b : b;
  return a + b + d + e + f;
}

int main(void) {
  // 1. Inline asm tied output + fixed-reg input collision
  int asm_ok = 1;
#ifdef __x86_64__
  int out = 0, ax = 17, ay = 25;
  __asm__("addl %2, %0" : "=r"(out) : "0"(ax), "a"(ay) : "cc");
  asm_ok = (out == 42);
#endif

  // 2. _Generic integer rank (long vs long long, plain char vs signed/unsigned)
  long lv = 1;
  long long llv = 2;
  char cv = 3;
  signed char scv = 4;
  unsigned char ucv = 5;
  int g1 = _Generic(1L, long: 1, long long: 2, default: 0);
  int g2 = _Generic(1LL, long: 1, long long: 2, default: 0);
  int g3 = _Generic(lv, long: 1, long long: 2, default: 0);
  int g4 = _Generic(llv, long: 1, long long: 2, default: 0);
  int g5 = _Generic((long long)0, long: 1, long long: 2, default: 0);
  int g6 = _Generic(cv, char: 1, signed char: 2, unsigned char: 3, default: 0);
  int g7 = _Generic(scv, char: 1, signed char: 2, unsigned char: 3, default: 0);
  int g8 = _Generic(ucv, char: 1, signed char: 2, unsigned char: 3, default: 0);

  // 3. paramDeclarator volatile pointer-to-array
  int pv = 77;
  int* volatile parr[1] = {&pv};
  int p_ok = (read_vol_ptr(parr) == 77);

  // 4. __VA_OPT__ with ##
  int va_ok = (PASTE_R(foo) == 10 && PASTE_R(foo, 1) == 20 &&
               PASTE_L() == 30 && PASTE_L(1) == 40 &&
               PASTE_B(x) == 50 && PASTE_B(x, 1) == 60);

  // 5. __atomic_* non-constant order/weak side effects + stdatomic.h additions
  atomic_int_least32_t al = 10;
  atomic_int_fast64_t af = 20;
  atomic_wchar_t aw = 30;
  (void)atomic_is_lock_free(&al);
  int kd = kill_dependency(atomic_load(&al));
  __atomic_store_n(&al, 15, next_order());
  int v1 = __atomic_load_n(&al, next_order());
  int exp = 15;
  int cas_ok = __atomic_compare_exchange_n(&al, &exp, 25, next_weak(), next_order(), next_order());
  int prev = __atomic_fetch_add(&al, 5, next_order());
  __atomic_thread_fence(next_order());
  int atom_ok = (kd == 10 && v1 == 15 && cas_ok == 1 && prev == 25 &&
                 atomic_load(&al) == 30 && atomic_load(&af) == 20 &&
                 atomic_load(&aw) == 30 && side_cnt == 16);

  // 6. _Alignas on local variable
  _Alignas(16) int aligned_local = 99;
  int al_ok = (((uintptr_t)&aligned_local & 15u) == 0 && aligned_local == 99);

  // 7. Lowering opts (UDiv/URem pow2, select(c,x,x), normBits)
  uint8_t ub = 200;
  int nc = norm_check(&ub, 0x80u, 1);  // 200 + 0 + (-128) + 1 + 0 = 73
  int opt_ok = (udiv32_pow2(0x80000013u) == (0x10000002u + 3u + 1u + 0x13u) &&
                udiv64_pow2((1ull << 63) + 37ull) == ((1ull << 59) + 2ull + 5ull + 1ull + 37ull) &&
                nc == 73);

  if (!asm_ok || g1 != 1 || g2 != 2 || g3 != 1 || g4 != 2 || g5 != 2 ||
      g6 != 1 || g7 != 2 || g8 != 3 || !p_ok || !va_ok || !atom_ok || !al_ok || !opt_ok)
    return 1;
  I(asm_ok + p_ok + va_ok + atom_ok + al_ok + opt_ok);
  I(nc);
  NL;
  return 0;
}
