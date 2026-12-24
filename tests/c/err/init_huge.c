// error: the initialized object is larger than 2 GB
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
int a[] = {[2000000000] = 1};
int main() { return a[0]; }
