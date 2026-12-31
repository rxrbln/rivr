// flags: -std=c++20
// error: cannot convert Source to Result
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
struct Source {};
struct Result {
  Result(Source&&);
  ~Result();
};
Result borrow(Source& s) { return s; }
