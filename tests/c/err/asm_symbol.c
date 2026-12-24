// error: a jump to a label that is not in the template
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// only: x86-64
__asm__("f: jmp puts");
int main() { return 0; }
