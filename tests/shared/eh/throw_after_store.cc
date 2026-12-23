// a handler reads what the function that threw stored through its argument
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
extern "C" int printf(const char*, ...);
#define NI __attribute__((noinline))

NI static void parse(int* pos, int bad) {
  *pos += 7;
  if (bad)
    throw 1;
  *pos += 1;
}
NI int run(int bad) {
  int pos = 0;
  try {
    parse(&pos, bad);
  } catch (int) {
    return pos;
  }
  return -pos;
}
struct Report {
  int v = 0;
  ~Report() { printf("%d ", v); }
};
NI static void count(int* pos, int bad) {
  *pos += 3;
  if (bad)
    throw 2;
  *pos += 1;
}
NI int nested(int bad) {
  int pos = 100;
  try {
    Report r;
    count(&r.v, bad);
    pos++;
  } catch (...) {
    pos *= 2;
  }
  return pos;
}

int main() {
  printf("%d %d\n", run(0), run(1));
  printf("%d\n", nested(0));
  printf("%d\n", nested(1));
}
