// A 64-bit atomic counter that two objects count up, on two threads (-DMAIN),
// compiled by rivr and by the C compiler: cmpxchg8b and the lock of the
// 32-bit targets without a native instruction must agree
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#ifdef MAIN
// no headers: the targets without a C library link both objects only
int pthread_create(unsigned long*, const void*, void* (*)(void*), void*);
int pthread_join(unsigned long, void**);
void* work2(void*);
#define work work1
_Atomic long long count = 0xffff0000;
#else
#define work work2
extern _Atomic long long count;
#endif

void* work(void* p) {
  for (int i = 0; i < 500000; i++) {
    count++;
    count -= 3;
    long long o = count;
    while (!__atomic_compare_exchange_n(&count, &o, o + 4, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
    }
  }
  return p;
}

#ifdef MAIN
int main(void) {
  unsigned long t;
  if (pthread_create(&t, 0, work2, 0))
    return 2;
  work1(0);
  pthread_join(t, 0);
  return count != 0xffff0000 + 2 * 500000 * 2LL;
}
#endif
