// rivr - profile-guided optimization (PGO) and call-graph function ordering
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "comp/ir.h"

// Instrument IRModule blocks and indirect call sites (-fprofile-generate),
// emitting a .fini_array hook that writes the binary RVPF profile to path.
void pgoInstrument(IRModule& M, const char* path);

// Load an RVPF profile (-fprofile-use) and apply block counts, branch
// probabilities, hot switch-case peeling, and indirect-call devirtualization.
void pgoApply(IRModule& M, const char* path);

// Compute a Pettis-Hansen / C3 call-graph function emission order over live
// functions: hot caller/callee clusters first, cold/init/fini functions last.
void orderFunctions(const IRModule& M, const Vec<u8>& done, Vec<u32>& order);
