#!/bin/sh
# rivr - loopback RFC 1035 DNS test driver for tests/tools/host.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
export LC_ALL=C

cat <<'EOF' > "$d/dnssrv.c"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int encode_name(unsigned char *dst, const char *name) {
    int n = 0;
    const char *p = name;
    while (*p) {
        const char *dot = strchr(p, '.');
        int len = dot ? (int)(dot - p) : (int)strlen(p);
        dst[n++] = (unsigned char)len;
        memcpy(dst + n, p, (size_t)len);
        n += len;
        if (!dot) break;
        p = dot + 1;
    }
    dst[n++] = 0;
    return n;
}

static int decode_qname(const unsigned char *b, int n, int off, char *out, int cap) {
    int o = 0;
    while (off < n) {
        int len = b[off++];
        if (len == 0) break;
        if (o > 0 && o < cap - 1) out[o++] = '.';
        for (int i = 0; i < len && off < n; i++) {
            if (o < cap - 1) out[o++] = (char)b[off];
            off++;
        }
    }
    out[o] = 0;
    return off;
}

int main(int argc, char **argv) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in sa = {0};
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = 0;
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) return 1;
    socklen_t sl = sizeof(sa);
    getsockname(fd, (struct sockaddr *)&sa, &sl);
    FILE *pf = fopen(argv[1], "w");
    fprintf(pf, "%u\n", (unsigned)ntohs(sa.sin_port));
    fclose(pf);

    unsigned char q[512], r[512];
    for (;;) {
        struct sockaddr_in peer;
        socklen_t pl = sizeof(peer);
        ssize_t qn = recvfrom(fd, q, sizeof(q), 0, (struct sockaddr *)&peer, &pl);
        if (qn < 12) continue;
        char qname[256];
        int qend = decode_qname(q, (int)qn, 12, qname, sizeof(qname));
        if (qend + 4 > qn) continue;
        uint16_t qtype = (uint16_t)((q[qend] << 8) | q[qend + 1]);
        int qsec = qend + 4;

        memcpy(r, q, (size_t)qsec);
        r[2] = 0x81;
        r[3] = 0x80;
        r[6] = 0; r[7] = 0; r[8] = 0; r[9] = 0; r[10] = 0; r[11] = 0;
        int rn = qsec;

        if (strcmp(qname, "missing.test") == 0) {
            r[3] = 0x83; /* NXDOMAIN */
        } else {
            unsigned char rdata[256];
            int rdlen = 0;
            uint16_t rtype = qtype;
            if (strcmp(qname, "example.test") == 0 && qtype == 1) {
                rdata[0] = 93; rdata[1] = 184; rdata[2] = 216; rdata[3] = 34;
                rdlen = 4;
            } else if (strcmp(qname, "example.test") == 0 && qtype == 28) {
                memset(rdata, 0, 16);
                rdata[0] = 0x20; rdata[1] = 0x01; rdata[2] = 0x0d; rdata[3] = 0xb8;
                rdata[15] = 0x01;
                rdlen = 16;
            } else if (strcmp(qname, "www.example.test") == 0 && qtype == 5) {
                rdlen = encode_name(rdata, "example.test");
            } else if (strcmp(qname, "example.test") == 0 && qtype == 15) {
                rdata[0] = 0; rdata[1] = 10;
                rdlen = 2 + encode_name(rdata + 2, "mail.example.test");
            } else if (strcmp(qname, "example.test") == 0 && qtype == 2) {
                rdlen = encode_name(rdata, "ns1.example.test");
            } else if (strcmp(qname, "example.test") == 0 && qtype == 16) {
                const char *txt = "v=spf1 -all";
                rdata[0] = (unsigned char)strlen(txt);
                memcpy(rdata + 1, txt, strlen(txt));
                rdlen = 1 + (int)strlen(txt);
            } else if (strcmp(qname, "1.0.0.127.in-addr.arpa") == 0 && qtype == 12) {
                rdlen = encode_name(rdata, "localhost");
            }
            if (rdlen > 0) {
                r[7] = 1;
                r[rn++] = 0xc0; r[rn++] = 12;
                r[rn++] = (unsigned char)(rtype >> 8); r[rn++] = (unsigned char)rtype;
                r[rn++] = 0; r[rn++] = 1;
                r[rn++] = 0; r[rn++] = 0; r[rn++] = 0; r[rn++] = 60;
                r[rn++] = (unsigned char)(rdlen >> 8); r[rn++] = (unsigned char)rdlen;
                memcpy(r + rn, rdata, (size_t)rdlen);
                rn += rdlen;
            }
        }
        sendto(fd, r, (size_t)rn, 0, (struct sockaddr *)&peer, pl);
    }
}
EOF
${CC:-cc} -O2 "$d/dnssrv.c" -o "$d/dnssrv" || exit 1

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
