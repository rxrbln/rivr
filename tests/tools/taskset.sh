#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
. tests/tools/driver.sh
cpu=$(awk '/^Cpus_allowed_list:/ {sub(/[-,].*/, "", $2);print $2}' /proc/self/status)
"$PROG" -pc $$ | grep -q 'current affinity list:'
"$PROG" -c "$cpu" sh -c 'grep "^Cpus_allowed_list:" /proc/self/status' | awk '{ print $2 }' > "$d/out"
test "$(cat "$d/out")" = "$cpu"
if "$PROG" -c 4-1 true 2>/dev/null; then exit 1; fi
echo ok
