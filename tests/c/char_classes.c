// sets of values tested by || and &&, as a value, a condition and in loops
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "rt.h"

#define NI __attribute__((noinline))

NI int vowel(int c) { return c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u'; }
NI int space(int c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f'; }
NI int alnum(int c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
NI int other(int c) { return c != 'a' && c != 'e' && c != 'i' && c != 'o' && c != 'u'; }
NI int ends(int c) { return c == -2147483647 - 1 || c == -1 || c == 1 || c == 3 || c == 2147483647; }
NI int around(int c) { return c == -9 || c == -4 || c == 0 || c == 5 || c == 11; }
NI int byte(unsigned char c) { return c == 0 || c == 7 || c == 63 || c == 64 || c == 255; }
NI int wide(long long c) { return c == 1 || c == 4 || c == 16 || c == 0x100000001ll || c == 0x100000004ll; }
NI int two(int c, int d) { return c == 'a' || d == 'e' || c == 'i' || d == 'o' || c == 'u'; }
NI int branch(int c) {
  if (c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u')
    return 7;
  return c;
}
NI int nested(int c, int d) { return (c == 1 || c == 4 || c == 9) && !(d == 2 || d == 5 || d == 11 || d == 3); }
static int calls;
NI int call(int c) {
  calls++;
  return c;
}
NI int effects(int c) { return call(c) == 1 || call(c) == 4 || call(c) == 9 || call(c) == 20; }
NI int count(const char* s) {
  int n = 0;
  for (; *s; s++)
    n += *s == 'a' || *s == 'e' || *s == 'i' || *s == 'o' || *s == 'u';
  return n;
}
NI int countN(const unsigned char* s, int len) {
  int n = 0;
  for (int i = 0; i < len; i++)
    n += s[i] == 'a' || s[i] == 'e' || s[i] == 'i' || s[i] == 'o' || s[i] == 'u';
  return n;
}

int main(void) {
  static const char text[] = "a quick brown fox jumps over the lazy dog, again and again";
  static const int far[] = {-2147483647 - 1, -2147483647, 2147483647, 2147483646, 1 << 30, 0x7fffff61, -159, 256 + 'a', 65536 + 'e'};
  unsigned h[13] = {0};
  for (int i = -300; i < 300 + (int)(sizeof far / sizeof *far); i++) {
    int c = i < 300 ? i : far[i - 300];
    int v[13] = {vowel(c), space(c), alnum(c), other(c), ends(c), around(c), byte((unsigned char)c),
                 wide(c) + 2 * wide(c + 0x100000000ll), two(c, c + 4), two(c + 1, c), branch(c), nested(c, c + 2) + nested(4, c), effects(c)};
    for (int k = 0; k < 13; k++)
      h[k] = h[k] * 31 + (unsigned)v[k];
  }
  for (int k = 0; k < 13; k++)
    U(h[k]);
  I(calls);
  NL;
  I(count(text));
  I(countN((const unsigned char*)text, sizeof text - 1));
  NL;
  return 0;
}
