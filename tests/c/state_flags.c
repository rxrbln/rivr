// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// A scanner's state keeps two flags across its laps: the test of a flag is
// not decided by the value the same lap gives it for the next one
#include "rt.h"

struct In {
  const char* s;
  int pos;
  int max;
  char digits[8];
};

__attribute__((noinline)) static int get(struct In* in) {
  int c = (unsigned char)in->s[in->pos];
  if (!c)
    return -1;
  in->pos++;
  return c;
}

// digits without redundant leading zeros
static void lex(struct In* in, int base) {
  char* p = in->digits;
  const int max = in->max < 0 ? 0x7fffffff : in->max;
  int state = 0, i = 0, n = 0, d;
  _Bool hasDigit = 0, hasZero = 0;
  int ch = get(in);
  while (state < 3 && n < max) {
    switch (state) {
    case 0:
      if (ch == '-') {
        p[i++] = ch;
        n++;
        ch = get(in);
      }
      state = 1;
      break;
    case 1:
      state = 2;
      if (base == 0 && ch == '0') {
        p[i++] = '0';
        n++;
        hasZero = 1;
        ch = get(in);
        base = 8;
      }
      break;
    case 2:
      if ((unsigned)ch - '0' < 10)
        d = ch - '0';
      else {
        state = 3;
        break;
      }
      if (d >= base) {
        state = 3;
        break;
      }
      n++;
      if (d == 0 && !hasDigit && hasZero) {
      } else if (i < 7) {
        p[i++] = ch;
        if (d != 0)
          hasDigit = 1;
        else
          hasZero = 1;
      }
      ch = get(in);
      break;
    }
  }
  p[i] = 0;
}

int main(void) {
  static const char* const text[] = {"0000000000007", "-00000000012", "100200x", "", "00"};
  for (int k = 0; k < 5; k++) {
    struct In in = {text[k], 0, -1, ""};
    lex(&in, 10);
    putstr(in.digits), putstr(" "), U(in.pos), NL;
  }
  struct In in = {"0000000000007", 0, -1, ""};
  lex(&in, 10);
  putstr(in.digits), NL;
  return 0;
}
