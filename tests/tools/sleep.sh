#!/bin/sh
# rivr - the cases of tests/tools/sleep.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
. "$(dirname "$0")/driver.sh"

run() { run_words "$@"; }

run 0
run 0.01
run 0.005s 0.005
run 0m
run 0h
run 0d
run
run abc
run 1x
run -x
rm -rf $d
