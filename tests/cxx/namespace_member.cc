// rivr - C++ declarations and lookup used in freestanding code
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"
namespace A {
int value(int x) { return x; }
}  // namespace A
namespace B {
int value(int x) { return x + 2; }
int call() {
  using namespace A;
  return value(3);
}
}  // namespace B

struct Device {
  template <int n>
  int read() { return n; }
};
int data[] = {1, 2, 4};
const auto* ptr = &data[2];
extern "C" {
extern int config[2];
int config[2]{3, 7};
}

int main() {
  Device d;
  auto read = &Device::read<9>;
  int i = 0;
  int(&a)[3] = (++i, data);
  putstr(B::call() == 5 && (d.*read)() == 9 && *ptr == 4 && a[i] == 2 && config[1] == 7 ? "OK\n" : "FAIL\n");
}
