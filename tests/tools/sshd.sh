#!/bin/sh
# rivr - loopback SSH-2 server test driver for tests/tools/sshd.rv using rivr ssh.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
export LC_ALL=C

RIVR_BIN=${RIVR:-build/rivr}
[ -x "$RIVR_BIN" ] || RIVR_BIN=/home/ai/src/rivr/build/rivr

$RIVR_BIN -O2 tests/tools/ssh.rv -o "$d/ssh" || exit 1

start_sshd() {
	port=$1
	shift
	: > "$d/srv.log"
	SSHPASS= $PROG -1 -v -i 127.0.0.1 -p "$port" "$@" 2> "$d/srv.log" &
	SRV_PID=$!
	i=0
	while [ $i -lt 50 ]; do
		grep -q "sshd: listening" "$d/srv.log" && return 0
		sleep 0.02
		i=$((i + 1))
	done
	return 1
}

echo "== stdout and exit 0"
start_sshd 22441 -u testuser -w secret || exit 1
SSHPASS=secret "$d/ssh" -p 22441 -l testuser 127.0.0.1 "echo hello-from-sshd" > "$d/out" 2> "$d/err"
rc=$?
wait "$SRV_PID"
echo "-- exit $rc"
cat "$d/out"

echo "== stderr and non-zero exit"
start_sshd 22442 -u testuser -w secret || exit 1
SSHPASS=secret "$d/ssh" -p 22442 -l testuser 127.0.0.1 "echo out-line; echo err-line >&2; exit 42" > "$d/out" 2> "$d/err"
rc=$?
wait "$SRV_PID"
echo "-- exit $rc"
sed 's/^/O: /' "$d/out"
sed 's/^/E: /' "$d/err"

echo "== stdin piping"
start_sshd 22443 -u testuser -w secret || exit 1
printf 'alpha\nbeta\ngamma\n' | SSHPASS=secret "$d/ssh" -p 22443 -l testuser 127.0.0.1 "tr a-z A-Z" > "$d/out" 2> "$d/err"
rc=$?
wait "$SRV_PID"
echo "-- exit $rc"
cat "$d/out"

echo "== wrong password rejected"
start_sshd 22444 -u testuser -w secret || exit 1
SSHPASS=wrong "$d/ssh" -p 22444 -l testuser 127.0.0.1 "echo should-not-run" > "$d/out" 2> "$d/err"
rc=$?
wait "$SRV_PID"
echo "-- exit $rc"
cat "$d/out"

echo "== none auth (no password)"
start_sshd 22445 -u testuser || exit 1
env -u SSHPASS "$d/ssh" -p 22445 -l testuser 127.0.0.1 "echo none-auth-ok" > "$d/out" 2> "$d/err"
rc=$?
wait "$SRV_PID"
echo "-- exit $rc"
cat "$d/out"

rm -rf "$d"
