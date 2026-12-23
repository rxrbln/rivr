// not-on: avr bfin i860
// modes: soft obj
/* loads, stores and fences of every C11 memory order on objects of 1 to 8
   bytes, floats among them (tests/fences.sh checks their instructions) */
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <stdatomic.h>
#include "rt.h"

#define OPS(T, N)                                     \
  T N##_relaxed(T* p, T v) {                          \
    T o;                                              \
    __atomic_store(p, &v, __ATOMIC_RELAXED);          \
    __atomic_load(p, &o, __ATOMIC_RELAXED);           \
    return o;                                         \
  }                                                   \
  T N##_ordered(T* p, T v) {                          \
    T o, n;                                           \
    __atomic_load(p + 1, &o, __ATOMIC_ACQUIRE);       \
    __atomic_store(p + 1, &v, __ATOMIC_RELEASE);      \
    __atomic_load(p + 1, &n, __ATOMIC_CONSUME);       \
    return o + n;                                     \
  }                                                   \
  T N##_seq(T* p, T v) {                              \
    T o, n = v + 1;                                   \
    __atomic_load(p, &o, __ATOMIC_SEQ_CST);           \
    __atomic_store(p, &n, __ATOMIC_SEQ_CST);          \
    __atomic_load(p, &n, __ATOMIC_SEQ_CST);           \
    return o + n;                                     \
  }                                                   \
  static T N##_a[2] = {3, 5};                         \
  static void N(void) {                               \
    I(N##_relaxed(N##_a, 100));                       \
    I(N##_ordered(N##_a, 11));                        \
    I(N##_seq(N##_a, 21));                            \
    I(N##_a[0]);                                      \
    I(N##_a[1]);                                      \
    NL;                                               \
  }
OPS(signed char, s8)
OPS(unsigned char, u8)
OPS(short, s16)
OPS(unsigned short, u16)
OPS(int, s32)
OPS(unsigned, u32)
OPS(long long, s64)
OPS(float, f32)
OPS(double, f64)

static _Atomic int data, ready;
static int plain;

void fences(void) {
  plain = 1;
  atomic_thread_fence(memory_order_release);
  atomic_store_explicit(&ready, 1, memory_order_relaxed);
  I(atomic_load_explicit(&ready, memory_order_relaxed));
  atomic_thread_fence(memory_order_acquire);
  I(plain);
  atomic_thread_fence(memory_order_acq_rel);
  plain = 2;
  atomic_thread_fence(memory_order_seq_cst);
  atomic_thread_fence(memory_order_relaxed);
  atomic_signal_fence(memory_order_seq_cst);
  I(plain);
  NL;
}

/* the last word written before the flag is seen after it, the next access
   steps the pointer (update forms) */
int stream(_Atomic int* p, int n) {
  int s = 0;
  for (int k = 0; k < n; k++)
    atomic_store_explicit(p++, k * k, memory_order_release);
  while (n--)
    s += atomic_load_explicit(--p, memory_order_acquire);
  return s;
}

int main(void) {
  static _Atomic int a[9];
  s8(), u8(), s16(), u16(), s32(), u32(), s64(), f32(), f64();
  fences();
  data = 4;
  I(data + stream(a, 9));
  I(a[8]);
  volatile int mo = __ATOMIC_ACQUIRE; /* an order unknown here is sequentially consistent */
  I(__atomic_load_n(&a[3], mo));
  _Bool b = 1;
  __atomic_clear(&b, __ATOMIC_RELEASE);
  I(b);
  NL;
  return 0;
}
