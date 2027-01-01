// flags: -std=c23
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#if 1ULL != 1 || 0x1uL != 1 || 0b1wb != 1 || 1uwb != 1 || 1wbu != 1
#error valid integer literal rejected
#endif
int main() { return 0; }
