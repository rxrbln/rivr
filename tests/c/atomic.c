// not-on: avr bfin i860
// modes: soft obj
/* GNU C __atomic and __sync builtins on integers, _Bool and pointers
   of 1 to 8 bytes, 64-bit loads and stores of every memory order (32-bit
   targets: through the lock) */
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <stdatomic.h>
#include "rt.h"

static unsigned long long g64 = 0x123456789abcdef0ull;
static unsigned g32 = 7;
static int arr[4];

static int twice(int x) {
  return 2 * x;
}
static int next(int x) {
  return x + 1;
}
static int (*_Atomic step)(int) = twice;

int main(void) {
  unsigned long long l = 0;
  U(__atomic_load_n(&g64, __ATOMIC_RELAXED));
  U(__atomic_load_n(&g64, __ATOMIC_ACQUIRE));
  U(__atomic_load_n(&g64, __ATOMIC_SEQ_CST));
  NL;
  __atomic_store_n(&g64, 0xfedcba9876543210ull, __ATOMIC_RELAXED);
  U(g64);
  __atomic_store_n(&g64, 0x8000000000000001ull, __ATOMIC_RELEASE);
  U(g64);
  __atomic_store_n(&l, 5, __ATOMIC_SEQ_CST);
  U(__atomic_load_n(&l, __ATOMIC_SEQ_CST));
  NL;
  U(__atomic_fetch_add(&g64, 0xffffffffull, __ATOMIC_SEQ_CST));
  U(__atomic_fetch_sub(&g64, 1, __ATOMIC_SEQ_CST));
  U(__atomic_exchange_n(&g64, 42, __ATOMIC_SEQ_CST));
  U(__sync_fetch_and_or(&g64, 0x100000000ull));
  U(g64);
  NL;
  unsigned long long e = 1;
  I(__atomic_compare_exchange_n(&g64, &e, 9, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST));
  U(e);
  I(__atomic_compare_exchange_n(&g64, &e, 9, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST));
  U(g64);
  I(__sync_bool_compare_and_swap(&g32, 7, 8));
  U(__sync_val_compare_and_swap(&g32, 7, 1));
  U(__atomic_fetch_xor(&g32, 3, __ATOMIC_RELAXED));
  U(__atomic_load_n(&g32, __ATOMIC_ACQUIRE));
  NL;
  int* p = arr;
  int* q = __atomic_fetch_add(&p, 2, __ATOMIC_SEQ_CST);
  I((char*)p - (char*)q); /* unscaled, as GCC */
  __atomic_store_n(&p, arr + 3, __ATOMIC_RELEASE);
  I(__atomic_load_n(&p, __ATOMIC_ACQUIRE) - arr);
  NL;
  /* bytes, halfwords and _Bool */
  static unsigned char cb[4] = {1, 2, 3, 4};
  short sh = -7;
  signed char sc = -1, sce = -1;
  _Bool fl = 0;
  U(__atomic_fetch_add(&cb[1], 255, __ATOMIC_SEQ_CST));
  U(__sync_fetch_and_xor(&cb[2], 0x80));
  I(__atomic_fetch_sub(&sh, 3, __ATOMIC_SEQ_CST));
  I(__atomic_compare_exchange_n(&sc, &sce, -128, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST));
  I(__atomic_exchange_n(&fl, 1, __ATOMIC_SEQ_CST));
  __atomic_store_n(&cb[3], 9, __ATOMIC_SEQ_CST);
  I(__atomic_load_n(&sc, __ATOMIC_SEQ_CST));
  U(cb[0]);
  U(cb[1]);
  U(cb[2]);
  U(cb[3]);
  I(sh);
  I(fl);
  NL;
  /* operation-then-fetch, nand, lock idioms, generic forms, lock-free queries */
  unsigned long long w = 10, r = 0, nv = 77, ex = 77;
  int i = 6;
  unsigned short us = 0xff0f;
  U(__atomic_add_fetch(&w, 5, __ATOMIC_SEQ_CST));
  U(__sync_sub_and_fetch(&w, 3));
  I(__atomic_or_fetch(&i, 9, __ATOMIC_RELAXED));
  I(__sync_xor_and_fetch(&i, 1));
  I(__atomic_and_fetch(&i, 12, __ATOMIC_ACQ_REL));
  U(__atomic_fetch_nand(&us, 0x00ff, __ATOMIC_SEQ_CST));
  U(__sync_nand_and_fetch(&us, 0xf0f0));
  I(__sync_fetch_and_nand(&i, 3));
  I(__atomic_nand_fetch(&i, -1, __ATOMIC_SEQ_CST));
  NL;
  int* pp = arr;
  U((char*)__atomic_add_fetch(&pp, 4, __ATOMIC_SEQ_CST) - (char*)arr);
  I(__sync_lock_test_and_set(&i, 5));
  __sync_lock_release(&i);
  I(i);
  _Bool flag = 0;
  I(__atomic_test_and_set(&flag, __ATOMIC_SEQ_CST));
  I(__atomic_test_and_set(&flag, __ATOMIC_SEQ_CST));
  __atomic_clear(&flag, __ATOMIC_SEQ_CST);
  I(flag);
  __atomic_load(&w, &r, __ATOMIC_SEQ_CST);
  U(r);
  __atomic_store(&w, &nv, __ATOMIC_SEQ_CST);
  U(w);
  __atomic_exchange(&w, &r, &nv, __ATOMIC_SEQ_CST);
  U(w);
  U(nv);
  I(__atomic_compare_exchange(&w, &ex, &r, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST));
  U(ex);
  I(__atomic_always_lock_free(sizeof(int), 0) == (ATOMIC_INT_LOCK_FREE == 2));
  I(__atomic_is_lock_free(1, 0) == (ATOMIC_CHAR_LOCK_FREE == 2));
  I(__atomic_always_lock_free(16, 0));
  NL;
  I(step(20));
  step = next;
  I(step(20));
  I(step == next);
  step = 0;
  I(!step);
  NL;
  return 0;
}
