#!/bin/sh
# rivr - fixed cases of the URL parser of examples/vm (tests/whatwg_url.cc)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only

cd "$(dirname "$0")/.." || exit 1
O=tmp/whatwg_url
mkdir -p $O
ulimit -c 0  # no limit of memory, the address sanitizer reserves terabytes
timeout ${RIVR_TIMEOUT:-300} ${CXX:-c++} -std=c++17 -O1 -g -Wall -Wextra ${SANITIZE--fsanitize=address,undefined} -I. tests/whatwg_url.cc -o $O/whatwg_url || exit 1
timeout ${RIVR_TIMEOUT:-300} $O/whatwg_url; r=$?
rm -rf $O; rmdir tmp 2>/dev/null
exit $r
