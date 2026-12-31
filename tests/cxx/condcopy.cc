// flags: -std=c++20
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

struct Name {
  int n;
  ~Name() {}
  Name(const char* s) : n(*s) {}
  Name(const Name& v) : n(v.n) {}
  Name(Name&& v) : n(v.n) { v.n = 0; }
  Name& operator=(Name&& v) {
    n = v.n;
    v.n = 0;
    return *this;
  }
};
Name prefix(const Name& x) { return x; }

int main() {
  Name name("method"), result("");
  volatile bool anon = true;
  result = anon ? (!name.n ? "?" : name) : prefix(!name.n ? "?" : name);
  if (name.n == 'm' && result.n == 'm')
    putstr("ok"), NL;
  return 0;
}
