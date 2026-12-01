#!/bin/sh
# rivr - test runner of hppa64 executables: as ELF32 (tests/narrow.cc) in
# narrow mode under qemu-hppa's PA-8700, the address space limited to 2 GB
# so that addresses stay positive in the 64-bit registers
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$(dirname "$0")/..
tool=$d/tmp/narrow
if [ ! -x $tool ] || [ $d/tests/narrow.cc -nt $tool ]; then
	${CXX:-g++} -O2 -std=c++17 -o $tool.$$ $d/tests/narrow.cc && mv $tool.$$ $tool || exit 125
fi
exe=$1
$tool "$exe" "$exe.n32" && chmod +x "$exe.n32" || exit 125
shift
exec qemu-hppa -cpu pa-8700 -R 0x80000000 "$exe.n32" "$@"
