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
