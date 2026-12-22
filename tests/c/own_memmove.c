/* loops that move memory call no memmove the program has left out: its own one nothing else calls */
#include "tests/c/rt.h"

void* memmove(void* d, const void* s, __SIZE_TYPE__ n) {
  char* a = d;
  const char* b = s;
  if (a < b)
    for (__SIZE_TYPE__ i = 0; i < n; i++)
      a[i] = b[i];
  else
    while (n--)
      a[n] = b[n];
  return d;
}

__attribute__((noinline)) void drop(int* p, long n) {
  for (long i = 0; i < n; i++)
    p[i] = p[i + 1];
}

int x[100];

int main(void) {
  for (int i = 0; i < 100; i++)
    x[i] = i;
  drop(x, 99);
  I(x[42]);
  I(x[98]);
  NL;
  return 0;
}
