// The address of an imported function is the same in every module: the
// library (-DLIB) by the C compiler, a second one (-DLIB2) and the program
// by rivr, dynamically linked by itself and as an object by the C compiler
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
typedef int (*F)(int);
int cb(int);
F getcb(void), getcb2(void), table2(int);
#ifdef LIB
int cb(int x) { return x; }
F getcb(void) { return cb; }
#elif defined(LIB2)
static const F table[] = {0, cb};
F getcb2(void) { return cb; }
F table2(int i) { return table[i]; }
#else
static const F ctable[] = {cb, cb};
F table[] = {0, cb};

int main(void) {
  volatile int one = 1;
  if (getcb() != cb || getcb2() != cb || table2(one) != cb)
    return 1;
  if (table[one] != cb || ctable[0] != cb || ctable[one] != cb || table[one](3) != 3 || ctable[0](4) != 4 || cb(5) != 5)
    return 2;
  return 0;
}
#endif
