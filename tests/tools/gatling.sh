#!/bin/sh
# rivr - loopback HTTP/1.1 and FTP test driver for tests/tools/gatling.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d/root/sub" || exit 1
export LC_ALL=C

printf '<html><body>hello gatling</body></html>\n' > "$d/root/index.html"
printf '0123456789abcdef\n' > "$d/root/data.txt"
printf 'from sub\n' > "$d/root/sub/hello.txt"
chmod 755 "$d/root" "$d/root/sub"
chmod 644 "$d/root/index.html" "$d/root/data.txt" "$d/root/sub/hello.txt"

cat <<'EOF' > "$d/test_client.c"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int pick_port(void) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) < 0) { close(fd); return -1; }
    socklen_t al = sizeof(a);
    if (getsockname(fd, (struct sockaddr *)&a, &al) < 0) { close(fd); return -1; }
    int p = ntohs(a.sin_port);
    close(fd);
    return p;
}

static int tcp_conn(int port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons((uint16_t)port);
    if (connect(fd, (struct sockaddr *)&a, sizeof(a)) < 0) { close(fd); return -1; }
    return fd;
}

static void send_all(int fd, const char *s, size_t n) {
    while (n > 0) {
        ssize_t r = write(fd, s, n);
        if (r <= 0) break;
        s += r;
        n -= (size_t)r;
    }
}

static void print_strip_cr(const char *s, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (s[i] != '\r') putchar((unsigned char)s[i]);
}

static void http_req(int port, const char *label, const char *req) {
    printf("== HTTP %s\n", label);
    int fd = tcp_conn(port);
    if (fd < 0) { printf("CONNECT FAIL\n"); return; }
    send_all(fd, req, strlen(req));
    char buf[4096];
    int last = '\n';
    ssize_t r;
    while ((r = read(fd, buf, sizeof(buf))) > 0) {
        print_strip_cr(buf, (size_t)r);
        last = (unsigned char)buf[r - 1];
    }
    if (last != '\n') putchar('\n');
    close(fd);
}

static void http_keepalive(int port) {
    printf("== HTTP keep-alive\n");
    int fd = tcp_conn(port);
    if (fd < 0) { printf("CONNECT FAIL\n"); return; }
    const char *r1 = "GET /data.txt HTTP/1.1\r\nHost: localhost\r\nConnection: keep-alive\r\n\r\n";
    const char *r2 = "GET /sub/hello.txt HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
    send_all(fd, r1, strlen(r1));
    /* Wait briefly for first response, then send second on same socket */
    char buf[4096];
    size_t got = 0;
    while (got < sizeof(buf) - 1) {
        ssize_t r = read(fd, buf + got, sizeof(buf) - 1 - got);
        if (r <= 0) break;
        got += (size_t)r;
        buf[got] = 0;
        if (strstr(buf, "0123456789abcdef\n")) break;
    }
    print_strip_cr(buf, got);
    send_all(fd, r2, strlen(r2));
    ssize_t r;
    while ((r = read(fd, buf, sizeof(buf))) > 0)
        print_strip_cr(buf, (size_t)r);
    close(fd);
}

static void http_stream_big(int port, size_t expected_len) {
    printf("== HTTP GET /big.bin\n");
    int fd = tcp_conn(port);
    if (fd < 0) { printf("CONNECT FAIL\n"); return; }
    const char *req = "GET /big.bin HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
    send_all(fd, req, strlen(req));
    char buf[8192];
    size_t total = 0, body = 0;
    int in_body = 0;
    unsigned int csum = 0;
    char hdr[1024];
    size_t hlen = 0;
    ssize_t r;
    while ((r = read(fd, buf, sizeof(buf))) > 0) {
        total += (size_t)r;
        if (!in_body) {
            size_t copy = (size_t)r;
            if (hlen + copy >= sizeof(hdr)) copy = sizeof(hdr) - 1 - hlen;
            memcpy(hdr + hlen, buf, copy);
            hlen += copy;
            hdr[hlen] = 0;
            char *sep = strstr(hdr, "\r\n\r\n");
            if (sep) {
                size_t hbytes = (size_t)(sep - hdr) + 4;
                size_t prev = total - (size_t)r;
                size_t boff = hbytes - prev;
                in_body = 1;
                for (size_t i = boff; i < (size_t)r; i++) {
                    csum = (csum * 31u) + (unsigned char)buf[i];
                    body++;
                }
            }
        } else {
            for (size_t i = 0; i < (size_t)r; i++) {
                csum = (csum * 31u) + (unsigned char)buf[i];
                body++;
            }
        }
    }
    close(fd);
    printf("big.bin body=%zu match=%d csum=%u\n", body, body == expected_len, csum);
}

static int ftp_readline(FILE *fp, char *buf, size_t cap) {
    if (!fgets(buf, (int)cap, fp)) return 0;
    size_t n = strlen(buf);
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = 0;
    return 1;
}

static void ftp_read_resp(FILE *fp, char *last, size_t cap, int norm_pasv) {
    char line[512];
    int multi = 0;
    char code[4] = {0};
    while (ftp_readline(fp, line, sizeof(line))) {
        if (norm_pasv && strncmp(line, "227 ", 4) == 0) {
            printf("227 Entering Passive Mode (127,0,0,1,P1,P2).\n");
        } else if (norm_pasv && strncmp(line, "229 ", 4) == 0) {
            printf("229 Entering Extended Passive Mode (|||PORT|).\n");
        } else {
            printf("%s\n", line);
        }
        strncpy(last, line, cap - 1);
        last[cap - 1] = 0;
        if (!multi) {
            if (strlen(line) >= 4 && line[3] == '-') {
                memcpy(code, line, 3);
                multi = 1;
            } else {
                break;
            }
        } else {
            if (strncmp(line, code, 3) == 0 && line[3] == ' ') break;
        }
    }
}

static int parse_pasv_port(const char *line) {
    const char *p = strchr(line, '(');
    if (!p) return -1;
    int h1, h2, h3, h4, p1, p2;
    if (sscanf(p + 1, "%d,%d,%d,%d,%d,%d", &h1, &h2, &h3, &h4, &p1, &p2) != 6) return -1;
    return p1 * 256 + p2;
}

static int parse_epsv_port(const char *line) {
    const char *p = strstr(line, "|||");
    if (!p) return -1;
    return atoi(p + 3);
}

static void read_data_port(int dport) {
    int dfd = tcp_conn(dport);
    if (dfd < 0) { printf("DATA CONNECT FAIL\n"); return; }
    char buf[4096];
    ssize_t r;
    while ((r = read(dfd, buf, sizeof(buf))) > 0)
        print_strip_cr(buf, (size_t)r);
    close(dfd);
}

static void ftp_test(int port) {
    printf("== FTP session\n");
    int fd = tcp_conn(port);
    if (fd < 0) { printf("FTP CONNECT FAIL\n"); return; }
    FILE *fp = fdopen(fd, "r+");
    if (!fp) { close(fd); return; }
    char last[512];

    ftp_read_resp(fp, last, sizeof(last), 0);

    const char *cmds[] = {
        "USER anonymous", "PASS test@", "SYST", "FEAT", "NOOP",
        "PWD", "CWD sub", "PWD", "CDUP", "PWD", "TYPE I", "SIZE data.txt"
    };
    for (size_t i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
        fprintf(fp, "%s\r\n", cmds[i]);
        fflush(fp);
        ftp_read_resp(fp, last, sizeof(last), 0);
    }

    /* PASV + LIST */
    fprintf(fp, "PASV\r\n"); fflush(fp);
    ftp_read_resp(fp, last, sizeof(last), 1);
    int p1 = parse_pasv_port(last);
    fprintf(fp, "LIST\r\n"); fflush(fp);
    ftp_read_resp(fp, last, sizeof(last), 0);
    printf("-- LIST data:\n");
    read_data_port(p1);
    ftp_read_resp(fp, last, sizeof(last), 0);

    /* PASV + RETR (connect before RETR to test both orders!) */
    fprintf(fp, "PASV\r\n"); fflush(fp);
    ftp_read_resp(fp, last, sizeof(last), 1);
    int p2 = parse_pasv_port(last);
    int dfd = tcp_conn(p2);
    fprintf(fp, "RETR data.txt\r\n"); fflush(fp);
    ftp_read_resp(fp, last, sizeof(last), 0);
    printf("-- RETR data.txt:\n");
    char buf[4096];
    ssize_t r;
    while ((r = read(dfd, buf, sizeof(buf))) > 0)
        print_strip_cr(buf, (size_t)r);
    close(dfd);
    ftp_read_resp(fp, last, sizeof(last), 0);

    /* EPSV + RETR sub/hello.txt */
    fprintf(fp, "EPSV\r\n"); fflush(fp);
    ftp_read_resp(fp, last, sizeof(last), 1);
    int p3 = parse_epsv_port(last);
    fprintf(fp, "RETR sub/hello.txt\r\n"); fflush(fp);
    ftp_read_resp(fp, last, sizeof(last), 0);
    printf("-- RETR sub/hello.txt:\n");
    read_data_port(p3);
    ftp_read_resp(fp, last, sizeof(last), 0);

    /* Traversal confinement + unknown cmd + QUIT */
    const char *tail[] = { "CWD /../../etc", "CWD /../..", "PWD", "FOOBAR", "QUIT" };
    for (size_t i = 0; i < sizeof(tail) / sizeof(tail[0]); i++) {
        fprintf(fp, "%s\r\n", tail[i]);
        fflush(fp);
        ftp_read_resp(fp, last, sizeof(last), 0);
    }

    fclose(fp);
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "ports") == 0) {
        int p1 = pick_port(), p2 = pick_port();
        if (p1 < 0 || p2 < 0) return 1;
        printf("%d %d\n", p1, p2);
        return 0;
    }
    if (argc == 3 && strcmp(argv[1], "wait") == 0) {
        int port = atoi(argv[2]);
        for (int i = 0; i < 100; i++) {
            int fd = tcp_conn(port);
            if (fd >= 0) { close(fd); return 0; }
            usleep(20000);
        }
        return 1;
    }
    if (argc == 4 && strcmp(argv[1], "run") == 0) {
        int hp = atoi(argv[2]), fp = atoi(argv[3]);
        http_req(hp, "GET /index.html", "GET /index.html HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
        http_req(hp, "GET /", "GET / HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
        http_req(hp, "GET /sub", "GET /sub HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
        http_req(hp, "GET /sub/", "GET /sub/ HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
        http_req(hp, "HEAD /data.txt", "HEAD /data.txt HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
        http_req(hp, "Range 2-5", "GET /data.txt HTTP/1.1\r\nHost: localhost\r\nRange: bytes=2-5\r\nConnection: close\r\n\r\n");
        http_req(hp, "Range -5", "GET /data.txt HTTP/1.1\r\nHost: localhost\r\nRange: bytes=-5\r\nConnection: close\r\n\r\n");
        http_req(hp, "Range 416", "GET /data.txt HTTP/1.1\r\nHost: localhost\r\nRange: bytes=99-\r\nConnection: close\r\n\r\n");
        http_req(hp, "GET /missing", "GET /missing HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
        http_req(hp, "GET /../etc/passwd", "GET /../etc/passwd HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
        http_req(hp, "GET /%64%61%74%61.txt", "GET /%64%61%74%61.txt HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
        http_req(hp, "POST /index.html", "POST /index.html HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
        http_req(hp, "Bad Request", "GARBAGE\r\n\r\n");
        http_keepalive(hp);
        http_stream_big(hp, 140000);
        ftp_test(fp);
        return 0;
    }
    return 1;
}
EOF

cc -O2 "$d/test_client.c" -o "$d/test_client" || exit 1

# generate a 140000-byte deterministic file (> 2 * 64 KiB chunks)
awk 'BEGIN { for (i = 0; i < 14000; i++) printf "0123456789" }' > "$d/root/big.bin"
chmod 644 "$d/root/big.bin"

set -- $("$d/test_client" ports)
HTTP_PORT=$1
FTP_PORT=$2
[ -n "$HTTP_PORT" ] && [ -n "$FTP_PORT" ] || exit 1

$PROG -i 127.0.0.1 -p "$HTTP_PORT" -f "$FTP_PORT" -c "$d/root" > "$d/srv.out" 2> "$d/srv.err" &
PID=$!
trap 'kill $PID 2>/dev/null; wait $PID 2>/dev/null; rm -rf "$d"' EXIT

"$d/test_client" wait "$HTTP_PORT" || exit 1
"$d/test_client" run "$HTTP_PORT" "$FTP_PORT" | sed 's/^\(d[^ ]* 1 ftp ftp \)[0-9][0-9]*/\1DIR/'

printf '== help\n'
$PROG --help
