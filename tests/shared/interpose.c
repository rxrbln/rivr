// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#ifdef DRIVER
int value = 1;
int hook(void) { return 2; }
unsigned char low(int x) { return x; }
int low_is(int x, int y);
int read_shared(void);
int (*address(void))(void);

int main(void) {
  return read_shared() != 4 || address() != hook || !low_is(0x12305, 5);
}
#else
int value = 10;
int hook(void) { return 11; }
int* pointer = &value;

int read_shared(void) { return value + hook() + *pointer; }
int (*address(void))(void) { return hook; }
unsigned char low(int x) { return x; }
int low_is(int x, int y) { return low(x) == y; }  // of a result with anything above
#endif
