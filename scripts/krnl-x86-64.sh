#!/bin/sh
# Build from the krnl root using the full rivr checkout at ./rivr.
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
r=rivr/build/rivr
test -x "$r" || make -C rivr
# krnl's TLS check invokes llvm-nm literally.
sed 's/llvm-nm /$(NM) /g' Makefile | make -f - -o "$r" ARCH=x86_64 \
    CXX="$r krnl-cc" AS="$r as" AR="$r ar" NM="$r nm" BOOT_STRIP="$r strip" \
    LD="$r ld" LLDLINK="$r ld" "$@"
