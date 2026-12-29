// flags: -c
// not-on: ppc-macos
// warning: #warning careful here
// warning: #warning "taken"
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#warning careful here
#ifdef NOT_DEFINED
#warning skipped
#else
#warning "taken"
#endif
int f(void) { return 1; }
