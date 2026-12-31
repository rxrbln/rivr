// flags: -std=c++23
// error: cannot convert Source to Result
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// A move-eligible return expression no longer falls back to an lvalue.
struct Source {};
struct Result {
  Result(Source&);
  ~Result();
};
Result make() {
  Source s;
  return s;
}
