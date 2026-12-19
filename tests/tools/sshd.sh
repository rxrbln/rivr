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

echo "== shell without a terminal"
start_sshd 22447 -u testuser -w secret || exit 1
printf 'echo shell-ok\nexit 17\n' | SSHPASS=secret "$d/ssh" -T -p 22447 -l testuser 127.0.0.1 > "$d/out" 2> "$d/err"
rc=$?
wait "$SRV_PID"
echo "-- exit $rc"
cat "$d/out"

echo "== interactive shell"
start_sshd 22448 -u testuser -w secret || exit 1
printf '%s\n' 'test -t 0 && test -t 1 && test -t 2 && echo "term=$TERM"' 'exit 23' |
	TERM=vt100 SSHPASS=secret "$d/ssh" -t -p 22448 -l testuser 127.0.0.1 > "$d/out" 2> "$d/err"
rc=$?
wait "$SRV_PID"
echo "-- exit $rc"
grep -q 'term=vt100' "$d/out" && echo tty-ok

# OpenSSH independently verifies the server's exchange signature.
if ssh -V 2>&1 | grep -q OpenSSH; then
	start_sshd 22446 -u testuser || exit 1
	if ! ssh -F /dev/null -T -o BatchMode=yes -o ConnectTimeout=5 \
	    -o StrictHostKeyChecking=accept-new -o UserKnownHostsFile="$d/known_hosts" \
	    -p 22446 testuser@127.0.0.1 'echo openssh-ok' > "$d/out" 2> "$d/err" ||
	    [ "$(cat "$d/out")" != openssh-ok ]; then
		echo "OpenSSH command failed"
		cat "$d/err" "$d/srv.log"
		kill "$SRV_PID" 2>/dev/null
		wait "$SRV_PID"
		exit 1
	fi
	wait "$SRV_PID"
fi

rm -rf "$d"
