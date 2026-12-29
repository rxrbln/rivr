// rivr - diagnostics: errors, warnings and notes with source locations
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "util.h"
#include <cstdarg>

// what the walks over the tree recurse into, on the driver's stack: statements,
// parentheses and prefixes, and the operators of one level (a + b + c, p.n.n)
const u32 MAX_NEST = 512, MAX_CHAIN = 100000;
inline u32 maxChain = MAX_CHAIN;  // what the stack has room for (comp/main.cc)

enum Warn : u8 {
  W_UNUSED_VARIABLE,
  W_UNUSED_PARAMETER,
  W_UNUSED_FUNCTION,
  W_UNUSED_VALUE,
  W_UNREACHABLE_CODE,
  W_TAUTOLOGICAL_COMPARE,
  W_SHIFT_COUNT,
  W_DIVISION_BY_ZERO,
  W_SHADOW,
  W_DANGLING,
  W_NULL_DEREFERENCE,
  W_ARRAY_BOUNDS,
  W_SELF_ASSIGN,
  W_SIZEOF_POINTER,
  W_DUPLICATED_BRANCHES,
  W_USE_AFTER_FREE,
  W_ATTRIBUTES,
  W_INCOMPATIBLE_POINTER,
  W_DISCARDED_QUALIFIERS,
  W_EXCESS_INIT,
  W_POINTER_COMPARE,
  W_DISTINCT_POINTERS,
  W_RETURN_MISMATCH,
  W_CPP,
  W_COUNT
};

const Loc noLoc = {0, 0, (u16)~0u, 0};

void verrorAt(const Loc& l, const char* fmt, va_list ap);
void errorAt(const Loc& l, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
void warnAt(Warn w, const Loc& l, const char* fmt, ...) __attribute__((format(printf, 3, 4)));
void noteAt(const Loc& l, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
bool warnEnabled(Warn w);

// handles -w, -Werror, -Wall, -W<name>, -Wno-<name>; false if not recognized
bool diagOption(std::string_view opt);
void printWarnings(u32 col);  // their names, to standard error from this column on
void setErrorLimit(u32 n);
u32 errorCount();
void resetDiagErrors();
void clearSrcFiles();
// prints the error summary and exits when errors were reported (or longjmps if trapped)
void exitOnErrors();
