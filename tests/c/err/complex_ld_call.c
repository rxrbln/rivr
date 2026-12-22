// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// error: returning complex long double is not supported yet
void call(long double _Complex (*get)(void)) { get(); }
