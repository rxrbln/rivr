// rivr - constant initialization: static initializers run at compile time
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "ir.h"

// a function that only initializes a global
struct StaticInit {
  u32 func, global;
  bool isConst;   // nothing changes the object afterwards, until it is destroyed
  bool readOnly;  // ... nor destroys it
};
// runs them, in order; those that are constant become the global's data
void evalInits(IRModule& M, const Vec<StaticInit>& inits);

// what a front end's constant expression refers to, given when it is reached
struct ConstSource {
  virtual void func(u32 f) = 0;    // M.funcs[f] without a body
  virtual void global(u32 g) = 0;  // M.globals[g], undefined
};
// a function that the evaluation has an own version of
bool isAllocation(std::string_view name);
// runs f, which only writes the global g: its data and references
bool evalConst(IRModule& M, IRFunc* f, u32 g, u32 steps, ConstSource& src, Global& out);
