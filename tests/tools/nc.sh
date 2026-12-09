#!/bin/sh
# rivr - the cases of tests/tools/nc.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
export LC_ALL=C

pids=""
cleanup() {
	for p in $pids; do
		kill -9 "$p" 2>/dev/null
	done
	rm -rf "$d"
}
trap cleanup EXIT

# pick high ports based on pid to avoid collisions
base=$((20000 + ($$ % 20000)))
p_tcp=$base
p_scan=$((base + 1))
p_udp=$((base + 2))
p_closed=$((base + 3))

echo "== tcp listen and client bidirectional"
(printf 'server-reply\n' | $PROG -l -w 2 127.0.0.1 "$p_tcp" > "$d/srv.out") &
spid=$!
pids="$pids $spid"
sleep 0.05
printf 'client-hello\n' | $PROG -w 2 127.0.0.1 "$p_tcp" > "$d/cli.out"
echo "-- cli exit $?"
wait "$spid"
echo "-- srv exit $?"
echo "srv got: $(cat "$d/srv.out")"
echo "cli got: $(cat "$d/cli.out")"

echo "== tcp zero-I/O scan (-z)"
$PROG -l -w 2 -p "$p_scan" < /dev/null > /dev/null &
zpid=$!
pids="$pids $zpid"
sleep 0.05
$PROG -z -w 1 127.0.0.1 "$p_scan"
echo "-- open exit $?"
wait "$zpid"
$PROG -z -w 1 127.0.0.1 "$p_closed"
echo "-- closed exit $?"

echo "== udp listen and client"
(printf 'pong\n' | $PROG -l -u -w 1 127.0.0.1 "$p_udp" > "$d/us.out") &
upid=$!
pids="$pids $upid"
sleep 0.05
printf 'ping\n' | $PROG -u -w 1 127.0.0.1 "$p_udp" > "$d/uc.out"
echo "-- ucli exit $?"
wait "$upid"
echo "-- usrv exit $?"
echo "usrv got: $(cat "$d/us.out")"
echo "ucli got: $(cat "$d/uc.out")"

echo "== errors"
$PROG 2> "$d/err"
echo "-- exit $?"
cat "$d/err"
