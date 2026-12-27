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
$RIVR_BIN -O2 tests/tools/nc.rv -o "$d/nc" || exit 1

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
grep -o "newkeys active.*" "$d/srv.log"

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

echo "== new keys within a transfer"
start_sshd 22450 -u testuser || exit 1
env -u SSHPASS "$d/ssh" -p 22450 -l testuser 127.0.0.1 "head -c 270000000 /dev/zero" 2> "$d/err" |
	wc -c | tr -d ' '
wait "$SRV_PID"
grep -c "newkeys active" "$d/srv.log"

# Packets by hand: with the strict key exchange any packet but its own ends the connection.
u32() { printf "\\000\\000\\$(printf %03o $(($1 / 256)))\\$(printf %03o $(($1 % 256)))"; }
str() {
	u32 ${#1}
	printf %s "$1"
}
packet() {
	cat > "$d/payload"
	n=$(wc -c < "$d/payload")
	pad=$((12 - (n + 1) % 8))
	u32 $((1 + n + pad))
	printf "\\$(printf %03o $pad)"
	cat "$d/payload"
	head -c $pad /dev/zero
}
ignore() { { printf '\002'; str ""; } | packet; }
kexinit() {
	{
		printf '\0240123456789abcdef'
		for s in "curve25519-sha256$1" ecdsa-sha2-nistp256 aes128-ctr aes128-ctr hmac-sha2-256 hmac-sha2-256 none none "" ""; do
			str "$s"
		done
		printf '\000'
		u32 0
	} | packet
}
ecdh_init() { { printf '\036'; u32 32; printf '\011'; head -c 31 /dev/zero; } | packet; }

echo "== packets within the first key exchange"
strict=,kex-strict-c-v00@openssh.com
port=22452
for packets in "kexinit $strict; ecdh_init" "ignore; kexinit $strict; ecdh_init" \
    "kexinit $strict; ignore; ecdh_init" "ignore; kexinit; ecdh_init"; do
	start_sshd $port -u testuser -w secret || exit 1
	{ printf 'SSH-2.0-test\r\n'; eval "$packets"; } | "$d/nc" -w 5 127.0.0.1 $port > "$d/out"
	wait "$SRV_PID"
	# the server's KEXINIT names its key's type, its answer to ecdh_init twice
	echo "$packets: $(tr -c 'a-z0-9-' '\n' < "$d/out" | grep -c '^ecdsa-sha2-nistp256$')"
	port=$((port + 1))
done
for packets in "kexinit ,kex-strict-s-v00@openssh.com" "ignore; kexinit ,kex-strict-s-v00@openssh.com"; do
	{ printf 'SSH-2.0-test\r\n'; eval "$packets"; } | "$d/nc" -l -w 5 127.0.0.1 $port > "$d/out" &
	SRV_PID=$!
	sleep 0.2
	env -u SSHPASS "$d/ssh" -p $port -l testuser 127.0.0.1 true 2> "$d/err"
	echo "-- exit $?"
	wait "$SRV_PID"
	mv "$d/out" "$d/out$port"
	port=$((port + 1))
done
echo "the client's ecdh_init: $(($(wc -c < "$d/out$((port - 2))") - $(wc -c < "$d/out$((port - 1))")))"

# OpenSSH independently verifies key exchange, ciphers, and publickey auth.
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
	if [ "$(ssh -V 2>&1 | sed 's/^OpenSSH_\([0-9]*\)\.\([0-9]\).*/\1\2/')" -ge 96 ] &&
	    ! grep -q "newkeys active (strict)" "$d/srv.log"; then
		echo "OpenSSH did not use the strict key exchange"
		cat "$d/srv.log"
		exit 1
	fi
	if ssh -Q kex 2>/dev/null | grep -qx mlkem768x25519-sha256; then
		if ! grep -q "kex=mlkem768x25519-sha256" "$d/srv.log" ||
		    ! grep -q "chacha20-poly1305@openssh.com" "$d/srv.log"; then
			echo "OpenSSH did not negotiate PQ KEX + ChaCha20-Poly1305"
			cat "$d/srv.log"
			exit 1
		fi
	fi
	if command -v ssh-keygen >/dev/null 2>&1 &&
	    ssh -Q kex 2>/dev/null | grep -qx mlkem768nistp256-sha256; then
		ssh-keygen -q -t ed25519 -N "" -f "$d/id_ed25519" || exit 1
		cp "$d/id_ed25519.pub" "$d/authorized_keys" || exit 1
		start_sshd 22449 -u testuser -k "$d/authorized_keys" || exit 1
		if ! ssh -F /dev/null -T -o BatchMode=yes -o ConnectTimeout=5 \
		    -o StrictHostKeyChecking=accept-new -o UserKnownHostsFile="$d/known_hosts" \
		    -o IdentitiesOnly=yes -i "$d/id_ed25519" \
		    -o KexAlgorithms=mlkem768nistp256-sha256 \
		    -p 22449 testuser@127.0.0.1 'echo pq-ed25519-ok' > "$d/out" 2> "$d/err" ||
		    [ "$(cat "$d/out")" != pq-ed25519-ok ]; then
			echo "OpenSSH PQ/Ed25519 auth failed"
			cat "$d/err" "$d/srv.log"
			kill "$SRV_PID" 2>/dev/null
			wait "$SRV_PID"
			exit 1
		fi
		wait "$SRV_PID"
	fi

	# A key with options, which sshd does not implement, must not log in.
	if command -v ssh-keygen >/dev/null 2>&1; then
		ssh-keygen -q -t ed25519 -N "" -f "$d/id_opt" || exit 1
		cp "$d/id_opt.pub" "$d/plain"
		echo "command=\"false\" $(cat "$d/id_opt.pub")" > "$d/restricted"
		: > "$d/logins"
		port=22460
		for keys in "$d/plain" "$d/restricted" ""; do
			start_sshd $port -u testuser -k "$keys" || exit 1
			ssh -F /dev/null -T -o BatchMode=yes -o ConnectTimeout=5 \
			    -o StrictHostKeyChecking=accept-new -o UserKnownHostsFile="$d/known_hosts" \
			    -o IdentitiesOnly=yes -i "$d/id_opt" \
			    -p $port testuser@127.0.0.1 "echo in: ${keys##*/}" >> "$d/logins" 2> "$d/err"
			wait "$SRV_PID"
			port=$((port + 1))
		done
		[ "$(cat "$d/logins")" = "in: plain" ] || {
			echo "logins by authorized_keys:"
			cat "$d/logins" "$d/srv.log"
		}
	fi
fi

rm -rf "$d"
