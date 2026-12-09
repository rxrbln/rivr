#!/bin/sh
# rivr - loopback HTTP/1.1, FTP, and TFTP test driver for tests/tools/curl.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d/ftp" "$d/tftp" || exit 1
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

cat <<'EOF' > "$d/ftpsrv.c"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

static void send_str(int fd, const char *s) {
    size_t n = strlen(s);
    while (n > 0) {
        ssize_t r = write(fd, s, n);
        if (r <= 0) break;
        s += r;
        n -= (size_t)r;
    }
}

static int read_line(int fd, char *buf, size_t cap) {
    size_t n = 0;
    while (n + 1 < cap) {
        char c;
        ssize_t r = read(fd, &c, 1);
        if (r <= 0) return n > 0 ? (int)n : -1;
        if (c == '\n') break;
        if (c != '\r') buf[n++] = c;
    }
    buf[n] = 0;
    return (int)n;
}

int main(int argc, char **argv) {
    const char *root = argv[2];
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
        send_str(cfd, "220-Welcome to test FTP\r\n220 Ready\r\n");
        char user[64] = {0};
        int authed = 0, dlfd = -1;
        char line[512];
        while (read_line(cfd, line, sizeof(line)) >= 0) {
            if (strncmp(line, "USER ", 5) == 0) {
                snprintf(user, sizeof(user), "%s", line + 5);
                send_str(cfd, "331 Password required\r\n");
            } else if (strncmp(line, "PASS ", 5) == 0) {
                const char *pw = line + 5;
                if (strcmp(user, "anonymous") == 0 ||
                    (strcmp(user, "alice") == 0 && strcmp(pw, "secret") == 0)) {
                    authed = 1;
                    send_str(cfd, "230 Logged in\r\n");
                } else {
                    send_str(cfd, "530 Login incorrect\r\n");
                }
            } else if (strncmp(line, "TYPE ", 5) == 0) {
                send_str(cfd, "200 Type set to I\r\n");
            } else if (strcmp(line, "PASV") == 0) {
                if (dlfd >= 0) close(dlfd);
                dlfd = socket(AF_INET, SOCK_STREAM, 0);
                struct sockaddr_in da = {0};
                da.sin_family = AF_INET;
                da.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                da.sin_port = 0;
                bind(dlfd, (struct sockaddr *)&da, sizeof(da));
                listen(dlfd, 4);
                socklen_t dlen = sizeof(da);
                getsockname(dlfd, (struct sockaddr *)&da, &dlen);
                unsigned p = ntohs(da.sin_port);
                char msg[128];
                snprintf(msg, sizeof(msg), "227 Entering Passive Mode (127,0,0,1,%u,%u)\r\n",
                    p >> 8, p & 0xff);
                send_str(cfd, msg);
            } else if (strncmp(line, "SIZE ", 5) == 0) {
                char path[512];
                snprintf(path, sizeof(path), "%s/%s", root, line + 5);
                struct stat st;
                if (stat(path, &st) == 0) {
                    char msg[128];
                    snprintf(msg, sizeof(msg), "213 %ld\r\n", (long)st.st_size);
                    send_str(cfd, msg);
                } else {
                    send_str(cfd, "550 No such file\r\n");
                }
            } else if (strcmp(line, "LIST") == 0 || strncmp(line, "LIST ", 5) == 0) {
                if (!authed || dlfd < 0) { send_str(cfd, "550 Not ready\r\n"); continue; }
                int dfd = accept(dlfd, NULL, NULL);
                send_str(cfd, "150 Opening data connection\r\n");
                send_str(dfd, "big.bin\r\nhello.txt\r\n");
                close(dfd);
                close(dlfd);
                dlfd = -1;
                send_str(cfd, "226 Transfer complete\r\n");
            } else if (strncmp(line, "RETR ", 5) == 0) {
                char path[512];
                snprintf(path, sizeof(path), "%s/%s", root, line + 5);
                FILE *f = authed ? fopen(path, "rb") : NULL;
                if (!f || dlfd < 0) {
                    if (f) fclose(f);
                    send_str(cfd, "550 No such file\r\n");
                    if (dlfd >= 0) { close(dlfd); dlfd = -1; }
                    continue;
                }
                int dfd = accept(dlfd, NULL, NULL);
                send_str(cfd, "150 Opening data connection\r\n");
                char buf[4096];
                size_t n;
                while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
                    size_t off = 0;
                    while (off < n) {
                        ssize_t w = write(dfd, buf + off, n - off);
                        if (w <= 0) break;
                        off += (size_t)w;
                    }
                }
                fclose(f);
                close(dfd);
                close(dlfd);
                dlfd = -1;
                send_str(cfd, "226 Transfer complete\r\n");
            } else if (strncmp(line, "STOR ", 5) == 0) {
                char path[512];
                snprintf(path, sizeof(path), "%s/%s", root, line + 5);
                FILE *f = authed ? fopen(path, "wb") : NULL;
                if (!f || dlfd < 0) {
                    if (f) fclose(f);
                    send_str(cfd, "550 Cannot store file\r\n");
                    if (dlfd >= 0) { close(dlfd); dlfd = -1; }
                    continue;
                }
                int dfd = accept(dlfd, NULL, NULL);
                send_str(cfd, "150 Ready to receive\r\n");
                char buf[4096];
                ssize_t n;
                while ((n = read(dfd, buf, sizeof(buf))) > 0)
                    fwrite(buf, 1, (size_t)n, f);
                fclose(f);
                close(dfd);
                close(dlfd);
                dlfd = -1;
                send_str(cfd, "226 Transfer complete\r\n");
            } else if (strcmp(line, "QUIT") == 0) {
                send_str(cfd, "221 Goodbye\r\n");
                break;
            } else {
                send_str(cfd, "502 Not implemented\r\n");
            }
        }
        if (dlfd >= 0) close(dlfd);
        close(cfd);
    }
    return 0;
}
EOF

cat <<'EOF' > "$d/tftpsrv.c"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

static void send_err(int fd, struct sockaddr_in *cli, unsigned short code, const char *msg) {
    unsigned char pkt[128];
    pkt[0] = 0; pkt[1] = 5;
    pkt[2] = (unsigned char)(code >> 8);
    pkt[3] = (unsigned char)(code & 0xff);
    size_t n = strlen(msg);
    memcpy(pkt + 4, msg, n + 1);
    sendto(fd, pkt, 4 + n + 1, 0, (struct sockaddr *)cli, sizeof(*cli));
}

static void send_ack(int fd, struct sockaddr_in *cli, unsigned short blk) {
    unsigned char ack[4] = {0, 4, (unsigned char)(blk >> 8), (unsigned char)(blk & 0xff)};
    sendto(fd, ack, 4, 0, (struct sockaddr *)cli, sizeof(*cli));
}

int main(int argc, char **argv) {
    const char *root = argv[2];
    int sfd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (bind(sfd, (struct sockaddr *)&addr, sizeof(addr)) < 0) return 1;
    socklen_t alen = sizeof(addr);
    if (getsockname(sfd, (struct sockaddr *)&addr, &alen) < 0) return 1;
    FILE *pf = fopen(argv[1], "w");
    if (!pf) return 1;
    fprintf(pf, "%d\n", ntohs(addr.sin_port));
    fclose(pf);

    for (;;) {
        unsigned char req[1024];
        struct sockaddr_in cli = {0};
        socklen_t clen = sizeof(cli);
        ssize_t r = recvfrom(sfd, req, sizeof(req), 0, (struct sockaddr *)&cli, &clen);
        if (r < 4) continue;
        unsigned short op = (unsigned short)((req[0] << 8) | req[1]);
        char *fname = (char *)(req + 2);
        char path[512];
        snprintf(path, sizeof(path), "%s/%s", root, fname);

        // open a distinct ephemeral TID socket per transfer (RFC 1350)
        int tfd = socket(AF_INET, SOCK_DGRAM, 0);
        struct sockaddr_in ta = {0};
        ta.sin_family = AF_INET;
        ta.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        ta.sin_port = 0;
        bind(tfd, (struct sockaddr *)&ta, sizeof(ta));
        struct timeval tv = {2, 0};
        setsockopt(tfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

        if (op == 1) {
            FILE *f = fopen(path, "rb");
            if (!f) {
                send_err(tfd, &cli, 1, "File not found");
                close(tfd);
                continue;
            }
            unsigned short blk = 1;
            for (;;) {
                unsigned char pkt[516];
                pkt[0] = 0; pkt[1] = 3;
                pkt[2] = (unsigned char)(blk >> 8);
                pkt[3] = (unsigned char)(blk & 0xff);
                size_t n = fread(pkt + 4, 1, 512, f);
                sendto(tfd, pkt, 4 + n, 0, (struct sockaddr *)&cli, sizeof(cli));
                unsigned char ack[64];
                ssize_t ar = recvfrom(tfd, ack, sizeof(ack), 0, NULL, NULL);
                if (ar < 4) break;
                if (n < 512) break;
                blk++;
            }
            fclose(f);
        } else if (op == 2) {
            FILE *f = fopen(path, "wb");
            if (!f) {
                send_err(tfd, &cli, 2, "Access violation");
                close(tfd);
                continue;
            }
            send_ack(tfd, &cli, 0);
            unsigned short expected = 1;
            for (;;) {
                unsigned char pkt[520];
                ssize_t dr = recvfrom(tfd, pkt, sizeof(pkt), 0, NULL, NULL);
                if (dr < 4) break;
                unsigned short dop = (unsigned short)((pkt[0] << 8) | pkt[1]);
                unsigned short blk = (unsigned short)((pkt[2] << 8) | pkt[3]);
                if (dop != 3) break;
                if (blk == expected) {
                    if (dr > 4) fwrite(pkt + 4, 1, (size_t)(dr - 4), f);
                    send_ack(tfd, &cli, blk);
                    expected++;
                    if (dr - 4 < 512) break;
                } else {
                    send_ack(tfd, &cli, blk);
                }
            }
            fclose(f);
        }
        close(tfd);
    }
    return 0;
}
EOF

cc -O2 "$d/srv.c" -o "$d/srv" || exit 1
cc -O2 "$d/ftpsrv.c" -o "$d/ftpsrv" || exit 1
cc -O2 "$d/tftpsrv.c" -o "$d/tftpsrv" || exit 1

# prepare test fixtures for FTP and TFTP
printf 'hello world\n' > "$d/ftp/hello.txt"
printf 'hello world\n' > "$d/tftp/hello.txt"
awk 'BEGIN { for (i = 0; i < 24576; i++) printf "%c", (i * 31 + 7) % 256 }' > "$d/ftp/big.bin"
awk 'BEGIN { for (i = 0; i < 512; i++) printf "%c", (i * 13 + 3) % 256 }' > "$d/tftp/exact512.bin"
awk 'BEGIN { for (i = 0; i < 1300; i++) printf "%c", (i * 29 + 11) % 256 }' > "$d/tftp/multi.bin"

"$d/srv" "$d/port" &
PID=$!
"$d/ftpsrv" "$d/fport" "$d/ftp" &
FPID=$!
"$d/tftpsrv" "$d/tport" "$d/tftp" &
TPID=$!
trap 'kill $PID $FPID $TPID 2>/dev/null; wait $PID $FPID $TPID 2>/dev/null; rm -rf "$d"' EXIT

i=0
while [ ! -s "$d/port" ] || [ ! -s "$d/fport" ] || [ ! -s "$d/tport" ]; do
    [ $i -ge 50 ] && exit 1
    sleep 0.05
    i=$((i + 1))
done
PORT=$(cat "$d/port")
FPORT=$(cat "$d/fport")
TPORT=$(cat "$d/tport")
[ -n "$PORT" ] && [ -n "$FPORT" ] && [ -n "$TPORT" ] || exit 1
BASE="http://127.0.0.1:$PORT"
FBASE="ftp://127.0.0.1:$FPORT"
TBASE="tftp://127.0.0.1:$TPORT"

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

# FTP tests
run "FTP RETR /hello.txt" "$FBASE/hello.txt"
run "FTP RETR binary" -o "$d/ftp_big.out" "$FBASE/big.bin"
cmp -s "$d/ftp/big.bin" "$d/ftp_big.out" && echo "cmp ok" || echo "cmp FAIL"
run "FTP LIST /" "$FBASE/"
run "FTP -T upload" -T "$d/ftp/big.bin" "$FBASE/uploaded.bin"
cmp -s "$d/ftp/big.bin" "$d/ftp/uploaded.bin" && echo "cmp ok" || echo "cmp FAIL"
run "FTP -u auth" -u "alice:secret" "$FBASE/hello.txt"
run "FTP url auth" "ftp://alice:secret@127.0.0.1:$FPORT/hello.txt"
run "FTP bad auth" -u "alice:wrong" "$FBASE/hello.txt"
run "FTP -I -v SIZE" -I -v "$FBASE/hello.txt"
run "FTP 550" "$FBASE/missing.txt"

# TFTP tests
run "TFTP RRQ small" "$TBASE/hello.txt"
run "TFTP RRQ exact 512" -o "$d/tftp_512.out" "$TBASE/exact512.bin"
cmp -s "$d/tftp/exact512.bin" "$d/tftp_512.out" && echo "cmp ok" || echo "cmp FAIL"
run "TFTP RRQ multi-block" -o "$d/tftp_multi.out" "$TBASE/multi.bin"
cmp -s "$d/tftp/multi.bin" "$d/tftp_multi.out" && echo "cmp ok" || echo "cmp FAIL"
run "TFTP WRQ exact 512" -T "$d/tftp/exact512.bin" "$TBASE/up512.bin"
cmp -s "$d/tftp/exact512.bin" "$d/tftp/up512.bin" && echo "cmp ok" || echo "cmp FAIL"
run "TFTP WRQ multi-block" -T "$d/tftp/multi.bin" "$TBASE/upmulti.bin"
cmp -s "$d/tftp/multi.bin" "$d/tftp/upmulti.bin" && echo "cmp ok" || echo "cmp FAIL"
run "TFTP ERROR" "$TBASE/nope.txt"

run "help" --help
run "unsupported protocol" "gopher://example.com/"
run "missing url"
