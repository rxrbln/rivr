#!/bin/sh
# rivr - loopback RFC 854 telnet test driver for tests/tools/telnet.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
export LC_ALL=C

cat <<'EOF' > "$d/tsrv.c"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

static void send_all(int fd, const unsigned char *p, size_t n) {
    while (n > 0) {
        ssize_t r = write(fd, p, n);
        if (r <= 0) break;
        p += r;
        n -= (size_t)r;
    }
}

static void send_str(int fd, const char *s) {
    send_all(fd, (const unsigned char *)s, strlen(s));
}

static size_t read_all_eof(int fd, unsigned char *buf, size_t cap) {
    size_t n = 0;
    while (n < cap) {
        ssize_t r = read(fd, buf + n, cap - n);
        if (r <= 0) break;
        n += (size_t)r;
    }
    return n;
}

static size_t read_exact(int fd, unsigned char *buf, size_t want) {
    size_t n = 0;
    while (n < want) {
        ssize_t r = read(fd, buf + n, want - n);
        if (r <= 0) break;
        n += (size_t)r;
    }
    return n;
}

static void send_hex_line(int fd, const char *prefix, const unsigned char *buf, size_t n) {
    send_str(fd, prefix);
    char hex[4];
    for (size_t i = 0; i < n; i++) {
        snprintf(hex, sizeof(hex), i ? " %02x" : "%02x", buf[i]);
        send_str(fd, hex);
    }
    send_str(fd, "\n");
}

int main(int argc, char **argv) {
    if (argc < 2) return 1;
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) < 0) return 1;
    if (listen(lfd, 16) < 0) return 1;
    socklen_t alen = sizeof(addr);
    if (getsockname(lfd, (struct sockaddr *)&addr, &alen) < 0) return 1;

    // also grab a guaranteed-unused port for connection refused test
    int rfd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in raddr = {0};
    raddr.sin_family = AF_INET;
    raddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    raddr.sin_port = 0;
    if (bind(rfd, (struct sockaddr *)&raddr, sizeof(raddr)) < 0) return 1;
    socklen_t rlen = sizeof(raddr);
    if (getsockname(rfd, (struct sockaddr *)&raddr, &rlen) < 0) return 1;
    int dead_port = ntohs(raddr.sin_port);
    close(rfd);

    FILE *pf = fopen(argv[1], "w");
    if (!pf) return 1;
    fprintf(pf, "%d %d\n", ntohs(addr.sin_port), dead_port);
    fclose(pf);

    for (int tc = 0; ; tc++) {
        int cfd = accept(lfd, NULL, NULL);
        if (cfd < 0) break;
        struct timeval tv = {2, 0};
        setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

        unsigned char buf[1024];
        if (tc == 0 || tc == 3) {
            // banner + echo after client half-close + trailer
            send_str(cfd, "Welcome to test telnet\r\n");
            size_t n = read_all_eof(cfd, buf, sizeof(buf));
            send_str(cfd, "ECHO:");
            send_all(cfd, buf, n);
            send_str(cfd, "BYE\r\n");
        } else if (tc == 1) {
            // RFC 854 option negotiation + NOP/GA/WONT/DONT
            const unsigned char neg[] = {
                255, 251, 1,   // IAC WILL ECHO -> expect IAC DO ECHO
                255, 251, 3,   // IAC WILL SGA  -> expect IAC DO SGA
                255, 251, 42,  // IAC WILL 42   -> expect IAC DONT 42
                255, 253, 99,  // IAC DO 99     -> expect IAC WONT 99
                255, 253, 3,   // IAC DO SGA    -> expect IAC WILL SGA
                255, 252, 1,   // IAC WONT ECHO -> accept
                255, 254, 99,  // IAC DONT 99   -> accept
                255, 241,      // IAC NOP       -> ignore
                255, 249,      // IAC GA        -> ignore
            };
            send_all(cfd, neg, sizeof(neg));
            size_t n = read_exact(cfd, buf, 15);
            send_hex_line(cfd, "NEG:", buf, n);
        } else if (tc == 2) {
            // IAC SB ... IAC SE skipping, IAC IAC passthrough, CR-NUL stripping
            const unsigned char wire[] = {
                'A',
                255, 250, 24, 1, 255, 255, 2, 255, 240,  // IAC SB 24 1 IAC IAC 2 IAC SE
                'B',
                255, 255,                                // IAC IAC -> literal 0xff
                'C', '\r', 0, 'D', '\n',                 // CR-NUL -> CR
            };
            send_all(cfd, wire, sizeof(wire));
            size_t n = read_all_eof(cfd, buf, sizeof(buf));
            send_hex_line(cfd, "WIRE:", buf, n);
        }
        close(cfd);
    }
    close(lfd);
    return 0;
}
EOF

cc -O2 "$d/tsrv.c" -o "$d/tsrv" || exit 1
"$d/tsrv" "$d/ports" &
PID=$!
trap 'kill $PID 2>/dev/null; wait $PID 2>/dev/null; rm -rf "$d"' EXIT

i=0
while [ ! -s "$d/ports" ]; do
    [ $i -ge 50 ] && exit 1
    sleep 0.05
    i=$((i + 1))
done
read PORT DEADPORT < "$d/ports"
[ -n "$PORT" ] && [ -n "$DEADPORT" ] || exit 1

run() {
    label=$1
    shift
    printf '== %s\n' "$label"
    $PROG "$@" < /dev/null > "$d/out" 2> "$d/err"
    echo "-- exit $?"
    tr -d '\r' < "$d/out"
    sed "s|$d/||g; s|:$DEADPORT:|:PORT:|g; s/^/E: /" "$d/err"
}

printf '== basic echo and half-close\n'
printf 'hello telnet\nline two\n' | $PROG 127.0.0.1 "$PORT" > "$d/out" 2> "$d/err"
echo "-- exit $?"
tr -d '\r' < "$d/out"
sed "s/^/E: /" "$d/err"

printf '== rfc854 negotiation\n'
(sleep 0.1) | $PROG 127.0.0.1 "$PORT" > "$d/out" 2> "$d/err"
echo "-- exit $?"
cat "$d/out"
sed "s/^/E: /" "$d/err"

printf '== iac escape and subnegotiation\n'
printf 'X\377Y\n' | $PROG 127.0.0.1 "$PORT" > "$d/out" 2> "$d/err"
echo "-- exit $?"
od -An -tx1 -v "$d/out" | tr -s ' \n' ' ' | sed 's/^ //; s/ $/\n/'
sed "s/^/E: /" "$d/err"

printf '== disable escape\n'
printf 'plain\n' | $PROG -e "" 127.0.0.1 "$PORT" > "$d/out" 2> "$d/err"
echo "-- exit $?"
tr -d '\r' < "$d/out"
sed "s/^/E: /" "$d/err"

run "help" --help
run "missing host"
run "invalid port zero" 127.0.0.1 0
run "invalid port text" 127.0.0.1 nope
run "invalid escape" -e xyz 127.0.0.1 "$PORT"
run "connection refused" 127.0.0.1 "$DEADPORT"
