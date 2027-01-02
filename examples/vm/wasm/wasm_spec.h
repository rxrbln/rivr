// Runs the official tests of WebAssembly
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include "wasm.h"

namespace rivr_wasm {

struct SpecOptions {
  Tier tier = Tier::Both;
  bool verifyIR = false;
  bool verbose = false;  // names each check that fails
  size_t jobs = 4;       // at the same time
  double seconds = 60;   // for one file
};

struct SpecResult {
  uint32_t passed = 0, failed = 0, skipped = 0;
  uint32_t first = 0, quick = 0, optimized = 0;  // functions, by the compiler of their code
};

// Files and folders with *.wast; with bothTiers each by either compiler alone
int runSpec(const std::vector<std::string>& paths, const SpecOptions& options, bool bothTiers);

}  // namespace rivr_wasm
