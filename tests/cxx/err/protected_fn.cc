// error: 'f' is a protected member of 'A'
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// rivr C++ test: a protected function from outside
class A {
protected:
  void f();
};
int main() {
  A* a = nullptr;
  a->f();
}
