// only: x86-64-windows i386-windows
// The functions Microsoft's compiler knows by name, declared again as its headers do
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <intrin.h>
#include "rt.h"

long __cdecl _InterlockedIncrement(long volatile *);
inline int same(int x) { return x + 1; }
int same(int);

int main(void) {
  long volatile n = 5;
  short volatile s = 7;
  __int64 volatile w = 1i64 << 40;
  void *volatile p = 0;
  unsigned long i = 99;
  I(_InterlockedIncrement(&n));
  I(_InterlockedDecrement16(&s));
  I(_InterlockedExchangeAdd(&n, 10));
  I(_InterlockedExchange(&n, 3));
  I(_InterlockedCompareExchange(&n, 8, 3));
  I(_InterlockedCompareExchange(&n, 9, 3));
  I(_InterlockedOr16(&s, 0x100));
  I(s);
  I(_InterlockedCompareExchange64(&w, 2, 1i64 << 40) >> 38);
  I(w);
  I(_InterlockedCompareExchangePointer(&p, (void *)&n, 0) == 0);
  I(p == (void *)&n);
  I(__iso_volatile_load32((int *)&n));
  I(_BitScanForward(&i, 0));
  I(_BitScanReverse(&i, 0x1234) + i);
  _ReadWriteBarrier();
  I(same(1));
  NL;
  return 0;
}
