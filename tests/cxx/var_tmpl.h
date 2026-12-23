// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "tests/c/rt.h"

template <class T>
int shared = sizeof(T);
template <class T>
inline int inlined = 20 + sizeof(T);
template <class T>
constexpr int constant = 30;

void bump();
int* address();
