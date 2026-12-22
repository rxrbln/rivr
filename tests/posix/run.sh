#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
ulimit -d "${RIVR_MEMLIMIT:-2097152}"
mkdir -p tmp
dir=$(mktemp -d "$PWD/tmp/posix.XXXXXXXX")
trap 'rm -rf "$dir"' EXIT
for tool in printf sh xargs; do
	timeout "${RIVR_TIMEOUT:-300}" "${RIVR:-build/rivr}" "${OPT:--O2}" "tests/tools/$tool.rv" -o "$dir/$tool"
done
timeout -k 5 "${RIVR_TIMEOUT:-300}" sh tests/posix/cases.sh "$dir" "$dir/sh" "$dir"
