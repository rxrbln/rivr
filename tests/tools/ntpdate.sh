#!/bin/sh
# rivr - loopback SNTP/NTPv4 test driver for tests/tools/ntpdate.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
export LC_ALL=C

cat <<'EOF' > "$d/srv.c"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define NTP_EPOCH_OFFSET 2208988800ULL
#define FIXED_UNIX_SEC   1767323045ULL /* 2026-01-02 03:04:05 UTC */

static void put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

int main(int argc, char **argv) {
    if (argc < 2) return 1;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return 1;
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) return 1;
    socklen_t alen = sizeof(addr);
    if (getsockname(fd, (struct sockaddr *)&addr, &alen) < 0) return 1;

    FILE *pf = fopen(argv[1], "w");
    if (!pf) return 1;
    fprintf(pf, "%d\n", ntohs(addr.sin_port));
    fclose(pf);

    for (int step = 0; step < 5; step++) {
        uint8_t req[64];
        struct sockaddr_in peer;
        socklen_t plen = sizeof(peer);
        ssize_t n = recvfrom(fd, req, sizeof(req), 0, (struct sockaddr *)&peer, &plen);
        if (n < 48) return 1;
        if (req[0] != 0x23) return 2;
        if (step == 4) break; /* silent timeout test */

        uint8_t resp[48];
        memset(resp, 0, sizeof(resp));
        resp[0] = (4 << 3) | 4; /* LI=0, VN=4, Mode=4 (server) */
        memcpy(resp + 24, req + 40, 8); /* originate timestamp */
        uint32_t ntp_sec = (uint32_t)(FIXED_UNIX_SEC + NTP_EPOCH_OFFSET);
        uint32_t ntp_frac = 0x80000000U; /* .500000s */
        put_be32(resp + 32, ntp_sec);
        put_be32(resp + 36, ntp_frac);
        put_be32(resp + 40, ntp_sec);
        put_be32(resp + 44, ntp_frac);

        if (step == 0) {
            resp[1] = 2;
        } else if (step == 1) {
            resp[1] = 1;
        } else if (step == 2) {
            resp[1] = 0;
            memcpy(resp + 12, "RATE", 4);
        } else if (step == 3) {
            resp[1] = 16;
        }
        sendto(fd, resp, sizeof(resp), 0, (struct sockaddr *)&peer, plen);
    }
    close(fd);
    return 0;
}
EOF

cc -O2 "$d/srv.c" -o "$d/srv" || exit 1
"$d/srv" "$d/port" &
spid=$!
trap 'kill -9 "$spid" 2>/dev/null; rm -rf "$d"' EXIT

i=0
while [ ! -s "$d/port" ] && [ $i -lt 50 ]; do
	sleep 0.02
	i=$((i + 1))
done
port=$(cat "$d/port")

echo "== query (-q -v)"
$PROG -q -v -p "$port" -t 2 127.0.0.1 > "$d/q.out" 2>&1
rc=$?
sed -E \
	-e "s/:$port\)/:PORT)/" \
	-e 's/offset [+-][0-9]+\.[0-9]{6}/offset OFFSET/' \
	-e 's/delay [+-][0-9]+\.[0-9]{6}/delay DELAY/' "$d/q.out"
echo "-- exit $rc"

echo "== debug (-d)"
$PROG -d -p "$port" -t 2 127.0.0.1 > "$d/d.out" 2>&1
rc=$?
sed -E \
	-e "s/port $port/port PORT/" \
	-e 's/^T1: [0-9]+\.[0-9]{9}$/T1: TS/' \
	-e 's/^T4: [0-9]+\.[0-9]{9}$/T4: TS/' \
	-e 's/offset [+-][0-9]+\.[0-9]{6}/offset OFFSET/' \
	-e 's/delay [+-][0-9]+\.[0-9]{6}/delay DELAY/' "$d/d.out"
echo "-- exit $rc"

echo "== kiss-o-death (stratum 0)"
$PROG -q -p "$port" -t 2 127.0.0.1 2>&1
echo "-- exit $?"

echo "== unsynchronized (stratum 16)"
$PROG -q -p "$port" -t 2 127.0.0.1 2>&1
echo "-- exit $?"

echo "== timeout"
$PROG -q -p "$port" -t 1 127.0.0.1 2>&1
echo "-- exit $?"

wait "$spid"

echo "== cli errors"
$PROG 2>&1
echo "-- missing exit $?"
$PROG -p 0 127.0.0.1 2>&1
echo "-- bad port exit $?"
$PROG -t 0 127.0.0.1 2>&1
echo "-- bad timeout exit $?"
