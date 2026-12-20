// modes: obj jit
/* statements: loops, switches with and without falling through, goto */
#include "rt.h"

static int loops(int n) {
  int s = 0, i;
  for (i = 0; i < n; i++) {
    if (i == 3)
      continue;
    if (i == 8)
      break;
    s += i;
  }
  I(i);
  do {
    if (--i == 5)
      continue;
    s += 100;
  } while (i > 2);
  while (1) {
    if (s++ > 1000)
      break;
    s *= 2;
  }
  for (;;) {
    for (int j = 0;; j++) {
      if (j > 4)
        goto out;
      s += j;
    }
  }
out:
  do
    s++;
  while (0);
  return s;
}

static int plain(int x) {
  switch (x) {
  case 1: return 10;
  case 2:
  case 3: x = 5; break;
  case -7: {
    int y = x * 2;
    x = y;
    break;
  }
  case 100 ... 200: x = 1; break;
  default: x++; break;
  }
  return x;
}

static int fall(int x) {
  int r = 0;
  switch (x) {
  case 0: r += 1;
  case 1: r += 10; /* falls through */
  case 2: r += 100; break;
  default: r = -1;
  case 5: r -= 5;
  }
  return r;
}

/* Duff's device: labels within a loop within the switch */
static void copy(char* to, const char* from, int n) {
  int k = (n + 3) / 4;
  switch (n % 4) {
  case 0: do { *to++ = *from++;
  case 3:      *to++ = *from++;
  case 2:      *to++ = *from++;
  case 1:      *to++ = *from++;
          } while (--k > 0);
  }
}

static int inner(int n) {
  int c = 0;
  for (int i = 0; i < n; i++) {
    switch (i % 4) {
    case 0: continue;
    case 1: c += 1; break;
    case 2:
      while (1) {
        if (c++ % 3 == 0)
          break;
      }
      break;
    }
    c += 100;
  }
  return c;
}

static int jumps(int n) {
  int i = 0, s = 0;
again:
  if (i < n) {
    s += i++;
    if (s > 50)
      goto done;
    goto again;
  }
  s = -s;
done:
  if (n == 2)
    goto inside;
  for (i = 0; i < 3; i++) {
  inside:
    s += 1000;
  }
  return s;
}

static long long wide(long long v) {
  switch (v) {
  case 0x100000000ll: return 1;
  case 1: return 2;
  case -1: return 3;
  default: return 4;
  }
}

// a condition (SH: movt) passed beside a shift that sets the flag anew
static int pick(int t, unsigned v) { return t * 10 + (int)v; }
static int (*volatile pickp)(int, unsigned) = pick;
static int flagArg(int a, int b, unsigned c) { return pickp(a == b, c >> 1); }

int main() {
  I(loops(20)); I(loops(5)); NL;
  for (int i = -8; i < 6; i++)
    I(plain(i));
  I(plain(150)); NL;
  for (int i = 0; i < 7; i++)
    I(fall(i));
  NL;
  char b[12] = {0};
  copy(b, "hello world", 11);
  putstr(b); NL;
  I(inner(13)); I(jumps(5)); I(jumps(30)); I(jumps(2)); NL;
  I(wide(0x100000000ll)); I(wide(0)); I(wide(1)); I(wide(-1)); NL;
  volatile int x = 3, y = 3, w = 4;
  volatile unsigned z = 5;
  I(flagArg(x, y, z)); I(flagArg(x, w, z)); NL;
}
