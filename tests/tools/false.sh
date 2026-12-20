#!/bin/sh
# rivr - the cases of tests/tools/false.rv (PROG=/bin/false tests/tools/false.sh DIR > tests/tools/false.expect)
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
. "$(dirname "$0")/driver.sh"

run() { run_words "$@"; }

run
run a b c
run --ignored
rm -rf $d
