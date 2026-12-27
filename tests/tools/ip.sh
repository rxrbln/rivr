#!/bin/sh
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
. tests/tools/driver.sh
"$PROG" addr show dev lo | grep -q 'inet 127.0.0.1/'
"$PROG" link show lo | grep -q '^lo: .* mtu '
"$PROG" route show > "$d/out"
if "$PROG" link show no-such-device; then exit 1; fi
if "$PROG" link set dev .. up 2>"$d/err"; then exit 1; fi
test ! -s "$d/err"
if "$PROG" addr add 192.0.2.1/33 dev lo 2>"$d/err"; then exit 1; fi
test ! -s "$d/err"
# Exercise mutations only in a disposable user and network namespace.
if command -v unshare >/dev/null && unshare -Urn true 2>/dev/null; then
	unshare -Urn sh -ec '
		"$PROG" link set lo up
		"$PROG" link set dev lo mtu 1400
		"$PROG" addr add 192.0.2.1/24 dev lo
		"$PROG" addr show dev lo | grep -q "192.0.2.1/24"
		"$PROG" route add 198.51.100.0/24 dev lo metric 4
		"$PROG" route show | grep -q "198.51.100.0/24 dev lo metric 4"
		"$PROG" route del 198.51.100.0/24 dev lo metric 4
		"$PROG" addr del 192.0.2.1/24 dev lo
		"$PROG" link set lo down
	'
fi
echo ok
