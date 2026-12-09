#!/bin/sh
# rivr - loopback HTTP/1.1 test driver for tests/tools/curl.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
export LC_ALL=C

cat <<'EOF' > "$d/srv.c"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static void send_all(int fd, const char *s, size_t n) {
    while (n > 0) {
        ssize_t r = write(fd, s, n);
        if (r <= 0) break;
        s += r;
        n -= (size_t)r;
    }
}

int main(int argc, char **argv) {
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
    FILE *pf = fopen(argv[1], "w");
    if (!pf) return 1;
    fprintf(pf, "%d\n", ntohs(addr.sin_port));
    fclose(pf);

    for (;;) {
        int cfd = accept(lfd, NULL, NULL);
        if (cfd < 0) break;
        char req[4096];
        size_t len = 0;
        char *hdr_end = NULL;
        while (len + 1 < sizeof(req)) {
            ssize_t r = read(cfd, req + len, sizeof(req) - 1 - len);
            if (r <= 0) break;
            len += (size_t)r;
            req[len] = 0;
            hdr_end = strstr(req, "\r\n\r\n");
            if (hdr_end) break;
        }
        if (!hdr_end) { close(cfd); continue; }
        size_t hdr_len = (size_t)(hdr_end - req) + 4;
        long cl = 0;
        char *clp = strstr(req, "Content-Length:");
        if (clp && clp < hdr_end) cl = strtol(clp + 15, NULL, 10);
        while (len < hdr_len + (size_t)cl && len + 1 < sizeof(req)) {
            ssize_t r = read(cfd, req + len, sizeof(req) - 1 - len);
            if (r <= 0) break;
            len += (size_t)r;
            req[len] = 0;
        }
        char method[16] = {0}, path[256] = {0};
        sscanf(req, "%15s %255s", method, path);
        char resp[2048];
        int rlen = 0;
        if (strcmp(path, "/hello") == 0) {
            if (strcmp(method, "HEAD") == 0)
                rlen = snprintf(resp, sizeof(resp),
                    "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 12\r\nConnection: close\r\n\r\n");
            else
                rlen = snprintf(resp, sizeof(resp),
                    "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 12\r\nConnection: close\r\n\r\nhello world\n");
        } else if (strcmp(path, "/chunked") == 0) {
            rlen = snprintf(resp, sizeof(resp),
                "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n5\r\nhello\r\n7\r\n chunk\n\r\n0\r\n\r\n");
        } else if (strcmp(path, "/eof") == 0) {
            rlen = snprintf(resp, sizeof(resp),
                "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\neof body\n");
        } else if (strcmp(path, "/echo") == 0) {
            char xval[128] = "none";
            char *xp = strstr(req, "X-Test:");
            if (xp && xp < hdr_end) {
                xp += 7;
                while (*xp == ' ') xp++;
                size_t i = 0;
                while (xp[i] && xp[i] != '\r' && xp[i] != '\n' && i + 1 < sizeof(xval)) {
                    xval[i] = xp[i];
                    i++;
                }
                xval[i] = 0;
            }
            char body[512];
            int blen = snprintf(body, sizeof(body), "method=%s x-test=%s body=%s\n", method, xval, req + hdr_len);
            rlen = snprintf(resp, sizeof(resp),
                "HTTP/1.1 200 OK\r\nContent-Length: %d\r\nConnection: close\r\n\r\n%s", blen, body);
        } else if (strcmp(path, "/redir") == 0) {
            rlen = snprintf(resp, sizeof(resp),
                "HTTP/1.1 302 Found\r\nLocation: /hello\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        } else {
            rlen = snprintf(resp, sizeof(resp),
                "HTTP/1.1 404 Not Found\r\nContent-Length: 9\r\nConnection: close\r\n\r\nnot found");
        }
        send_all(cfd, resp, (size_t)rlen);
        close(cfd);
    }
    return 0;
}
EOF

cc -O2 "$d/srv.c" -o "$d/srv" || exit 1
"$d/srv" "$d/port" &
PID=$!
trap 'kill $PID 2>/dev/null; wait $PID 2>/dev/null; rm -rf "$d"' EXIT

i=0
while [ ! -s "$d/port" ] && [ $i -lt 50 ]; do
    sleep 0.05
    i=$((i + 1))
done
PORT=$(cat "$d/port")
[ -n "$PORT" ] || exit 1
BASE="http://127.0.0.1:$PORT"

run() {
    label=$1
    shift
    printf '== %s\n' "$label"
    $PROG "$@" > "$d/out" 2> "$d/err"
    echo "-- exit $?"
    tr -d '\r' < "$d/out"
    sed "s|$d/||g; s/^/E: /" "$d/err"
}

run "GET /hello" "$BASE/hello"
run "GET /chunked" "$BASE/chunked"
run "GET /eof" "$BASE/eof"
run "POST /echo" -d "a=1&b=2" -H "X-Test: ok" "$BASE/echo"
run "HEAD /hello" -I "$BASE/hello"
run "GET -i /hello" -i "$BASE/hello"
run "GET -o /hello" -o "$d/saved" "$BASE/hello"
printf '== saved\n'
cat "$d/saved"
run "GET -f /404" -f "$BASE/404"
run "GET -fs /404" -f -s "$BASE/404"
run "GET -L /redir" -L "$BASE/redir"
run "help" --help
run "unsupported protocol" "ftp://example.com/"
run "missing url"
