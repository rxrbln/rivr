#!/bin/sh
# rivr - loopback DHCPv4 test driver for tests/tools/dhclient.rv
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

static void put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint32_t get_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static int find_opt(const uint8_t *pkt, ssize_t len, uint8_t code,
                    const uint8_t **val) {
    ssize_t i = 240;
    while (i < len) {
        if (pkt[i] == 0) { i++; continue; }
        if (pkt[i] == 255) break;
        if (i + 2 > len) break;
        int olen = pkt[i + 1];
        if (i + 2 + olen > len) break;
        if (pkt[i] == code) {
            *val = pkt + i + 2;
            return olen;
        }
        i += 2 + olen;
    }
    return -1;
}

static size_t build_reply(uint8_t *out, const uint8_t *req, uint8_t msg_type,
                          uint32_t yiaddr, int with_lease) {
    memset(out, 0, 300);
    out[0] = 2; /* BOOTREPLY */
    out[1] = 1; /* HTYPE_ETHER */
    out[2] = 6; /* HLEN_ETHER */
    memcpy(out + 4, req + 4, 4);   /* xid */
    put_be32(out + 16, yiaddr);    /* yiaddr */
    put_be32(out + 20, 0x7f000001U); /* siaddr = 127.0.0.1 */
    memcpy(out + 28, req + 28, 6); /* chaddr */
    put_be32(out + 236, 0x63825363U);

    size_t off = 240;
    out[off++] = 53; out[off++] = 1; out[off++] = msg_type;
    out[off++] = 54; out[off++] = 4; put_be32(out + off, 0x7f000001U); off += 4;
    if (with_lease) {
        out[off++] = 1; out[off++] = 4; put_be32(out + off, 0xffffff00U); off += 4;
        out[off++] = 3; out[off++] = 4; put_be32(out + off, 0xc0000201U); off += 4;
        out[off++] = 6; out[off++] = 8;
        put_be32(out + off, 0xc0000235U); off += 4; /* 192.0.2.53 */
        put_be32(out + off, 0xc0000236U); off += 4; /* 192.0.2.54 */
        out[off++] = 51; out[off++] = 4; put_be32(out + off, 3600U); off += 4;
    }
    out[off++] = 255;
    return off < 300 ? 300 : off;
}

int main(int argc, char **argv) {
    if (argc < 3) return 1;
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

    FILE *log = fopen(argv[2], "w");
    if (!log) return 1;

    /* 6 packets total:
     * 0: DISCOVER (aa:..) -> OFFER 192.0.2.42
     * 1: REQUEST  (aa:..) -> ACK   192.0.2.42
     * 2: DISCOVER (11:..) -> OFFER 192.0.2.99
     * 3: REQUEST  (11:..) -> NAK
     * 4: RELEASE  (aa:..) -> logged
     * 5: DISCOVER (de:..) -> silent timeout
     */
    for (int step = 0; step < 6; step++) {
        uint8_t req[600], resp[600];
        struct sockaddr_in peer;
        socklen_t plen = sizeof(peer);
        ssize_t n = recvfrom(fd, req, sizeof(req), 0, (struct sockaddr *)&peer, &plen);
        if (n < 240 || req[0] != 1 || get_be32(req + 236) != 0x63825363U) return 2;

        const uint8_t *mt = NULL;
        if (find_opt(req, n, 53, &mt) != 1) return 3;

        if (step == 0 && *mt == 1) {
            size_t rlen = build_reply(resp, req, 2, 0xc000022aU, 1); /* 192.0.2.42 */
            sendto(fd, resp, rlen, 0, (struct sockaddr *)&peer, plen);
        } else if (step == 1 && *mt == 3) {
            const uint8_t *rip = NULL, *sid = NULL;
            if (find_opt(req, n, 50, &rip) != 4 || get_be32(rip) != 0xc000022aU) return 4;
            if (find_opt(req, n, 54, &sid) != 4 || get_be32(sid) != 0x7f000001U) return 5;
            size_t rlen = build_reply(resp, req, 5, 0xc000022aU, 1);
            sendto(fd, resp, rlen, 0, (struct sockaddr *)&peer, plen);
        } else if (step == 2 && *mt == 1) {
            size_t rlen = build_reply(resp, req, 2, 0xc0000263U, 1); /* 192.0.2.99 */
            sendto(fd, resp, rlen, 0, (struct sockaddr *)&peer, plen);
        } else if (step == 3 && *mt == 3) {
            size_t rlen = build_reply(resp, req, 6, 0, 0); /* DHCPNAK */
            sendto(fd, resp, rlen, 0, (struct sockaddr *)&peer, plen);
        } else if (step == 4 && *mt == 7) {
            fprintf(log, "srv: received DHCPRELEASE from %02x:%02x:%02x:%02x:%02x:%02x\n",
                    req[28], req[29], req[30], req[31], req[32], req[33]);
            fflush(log);
        } else if (step == 5 && *mt == 1) {
            /* silent timeout */
        } else {
            return 6;
        }
    }
    fclose(log);
    close(fd);
    return 0;
}
EOF

cc -O2 "$d/srv.c" -o "$d/srv" || exit 1
"$d/srv" "$d/port" "$d/srv.log" &
spid=$!
trap 'kill -9 "$spid" 2>/dev/null; rm -rf "$d"' EXIT

i=0
while [ ! -s "$d/port" ] && [ $i -lt 50 ]; do
	sleep 0.02
	i=$((i + 1))
done
port=$(cat "$d/port")

echo "== DORA (-n -v -1)"
$PROG -n -v -1 -s 127.0.0.1 -p "$port" -t 2 -m aa:bb:cc:dd:ee:ff 2>&1
echo "-- exit $?"

echo "== DHCPNAK (-n -v -1)"
$PROG -n -v -1 -s 127.0.0.1 -p "$port" -t 2 -m 11:22:33:44:55:66 2>&1
echo "-- exit $?"

echo "== DHCPRELEASE (-r -v)"
$PROG -r -v -s 127.0.0.1 -p "$port" -t 2 -m aa:bb:cc:dd:ee:ff 2>&1
echo "-- exit $?"

echo "== timeout (-n -1 -t 1)"
$PROG -n -1 -s 127.0.0.1 -p "$port" -t 1 -m de:ad:be:ef:00:01 2>&1
echo "-- exit $?"

wait "$spid"
echo "-- srv exit $?"
cat "$d/srv.log"

echo "== cli errors"
$PROG -m badmac -s 127.0.0.1 2>&1
echo "-- bad mac exit $?"
$PROG -p 0 -m aa:bb:cc:dd:ee:ff -s 127.0.0.1 2>&1
echo "-- bad port exit $?"
$PROG -t 0 -m aa:bb:cc:dd:ee:ff -s 127.0.0.1 2>&1
echo "-- bad timeout exit $?"
$PROG -n -s 127.0.0.1 nonexistent_iface0 2>&1
echo "-- bad iface exit $?"
