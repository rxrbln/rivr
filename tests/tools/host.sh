#!/bin/sh
# rivr - loopback RFC 1035 DNS test driver for tests/tools/host.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
export LC_ALL=C

${CC:-cc} -O2 tests/tools/lib/dns-server.c -o "$d/dnssrv" || exit 1

spid=""
cleanup() {
	if [ -n "$spid" ]; then
		kill -9 "$spid" 2>/dev/null
		wait "$spid" 2>/dev/null
	fi
	rm -rf "$d"
}
trap cleanup EXIT

rm -f "$d/port"
"$d/dnssrv" "$d/port" &
spid=$!
for _ in 1 2 3 4 5 6 7 8 9 10; do
	[ -s "$d/port" ] && break
	sleep 0.05
done
port=$(cat "$d/port")

echo "== A"
$PROG -p "$port" example.test 127.0.0.1
echo "-- exit $?"
echo "== AAAA"
$PROG -p "$port" -t AAAA example.test 127.0.0.1
echo "-- exit $?"
echo "== CNAME"
$PROG -p "$port" -t CNAME www.example.test 127.0.0.1
echo "-- exit $?"
echo "== MX"
$PROG -p "$port" -t MX example.test 127.0.0.1
echo "-- exit $?"
echo "== NS"
$PROG -p "$port" -t NS example.test 127.0.0.1
echo "-- exit $?"
echo "== TXT"
$PROG -p "$port" -t TXT example.test 127.0.0.1
echo "-- exit $?"
echo "== PTR (reverse IPv4)"
$PROG -p "$port" 127.0.0.1 127.0.0.1
echo "-- exit $?"
echo "== NXDOMAIN"
$PROG -p "$port" missing.test 127.0.0.1
echo "-- exit $?"
