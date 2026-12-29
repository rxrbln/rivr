// variables and functions that a function declares: of the namespace around it
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "../c/rt.h"

int y = 2;
int g(int v) { return v + 100; }
extern "C" int plain;
namespace a {
int variable() {
  extern int y;
  return y;
}
int lambda() {
  extern int y;
  auto l = [] { return y; };
  return l();
}
int function() {
  int g(int);
  return g(3);
}
struct S {
  int member() {
    extern int y, z[];
    return y + z[1];
  }
};
template <class T>
T instance() {
  extern int y;
  return y;
}
int unmangled() { return plain; }
namespace b {
int nested() {
  extern int y;
  {
    extern int y;
    return y;
  }
}
int y = 50;
}  // namespace b
int y = 30, z[2] = {4, 5};
int g(int v) { return v + 1; }
}  // namespace a
int plain = 6;
int global() {
  extern int y;
  return y;
}

namespace c {
extern "C" int single = 8;
static int own = 9;
const int constant = 10;
int inner() {
  extern int single;
  extern int own;
  extern const int constant;
  return single + own * 100 + constant * 10000;
}
int parameter(int single) {
  {
    extern int single;
    return single;
  }
}
}  // namespace c
namespace {
int hidden() {
  extern int inside;
  return inside;
}
int inside = 12, both = 13;
}  // namespace
namespace {
int reopened() {
  extern int inside, both, later;
  return inside + later;
}
}  // namespace
namespace {
int later = 14;
}
namespace d {
int function() {
  extern int both;
  return both;
}
int both = 15;
}  // namespace d
extern "C" {
namespace {
int linkage() {
  extern int plain;
  return plain;
}
}  // namespace
}

int main() {
  I(a::variable()), I(a::lambda()), I(a::function()), I(a::S().member()), I(a::instance<int>()), I(a::unmangled()), I(global()), I(a::b::nested()), I(c::inner()), I(hidden()), I(c::parameter(1)), I(reopened()), I(d::function()), I(linkage()), NL;
  return 0;
}
