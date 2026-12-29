// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#ifdef DRIVER
int value = 1;
int hook(void) { return 2; }
unsigned char low(int x) { return x; }
int low_is(int x, int y);
int more(int x) { return x * 2; }
int calls(int x);
int read_shared(void);
int (*address(void))(void);

int main(void) {
  return read_shared() != 4 || address() != hook || !low_is(0x12305, 5) || calls(5) != 210;
}
#else
int value = 10;
int hook(void) { return 11; }
int* pointer = &value;

int read_shared(void) { return value + hook() + *pointer; }
int (*address(void))(void) { return hook; }
unsigned char low(int x) { return x; }
int low_is(int x, int y) { return low(x) == y; }  // of a result with anything above
int more(int x) { return x + 1; }
int (*volatile also)(int) = more;
int calls(int x) {  // each one leaves the library
  int a = more(x), b = more(a);
  return a * 100 / 10 + b + hook() + also(b) + also(a) + more(x + 9);
}
#endif
