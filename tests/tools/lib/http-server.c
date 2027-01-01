// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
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
        } else if (strcmp(path, "/echo-auth") == 0) {
            const int authorization = strstr(req, "\r\nAuthorization:") != NULL;
            const int cookie = strstr(req, "\r\nCookie:") != NULL;
            char body[96];
            int blen = snprintf(body, sizeof(body), "authorization=%s cookie=%s\n",
                authorization ? "yes" : "no", cookie ? "yes" : "no");
            rlen = snprintf(resp, sizeof(resp),
                "HTTP/1.1 200 OK\r\nContent-Length: %d\r\nConnection: close\r\n\r\n%s", blen, body);
        } else if (strcmp(path, "/redir-auth") == 0) {
            rlen = snprintf(resp, sizeof(resp),
                "HTTP/1.1 302 Found\r\nLocation: /echo-auth\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        } else if (strcmp(path, "/redir-host") == 0) {
            rlen = snprintf(resp, sizeof(resp),
                "HTTP/1.1 302 Found\r\nLocation: http://localhost:%u/echo-auth\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
                ntohs(addr.sin_port));
        } else if (strcmp(path, "/redir-chain") == 0) {
            rlen = snprintf(resp, sizeof(resp),
                "HTTP/1.1 302 Found\r\nLocation: http://localhost:%u/redir-back\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
                ntohs(addr.sin_port));
        } else if (strcmp(path, "/redir-back") == 0) {
            rlen = snprintf(resp, sizeof(resp),
                "HTTP/1.1 302 Found\r\nLocation: http://127.0.0.1:%u/echo-auth\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
                ntohs(addr.sin_port));
        } else if (strcmp(path, "/redir-cross") == 0 && argc > 3) {
            rlen = snprintf(resp, sizeof(resp),
                "HTTP/1.1 302 Found\r\nLocation: http://127.0.0.1:%s/echo-auth\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
                argv[3]);
        } else if (strcmp(path, "/redir") == 0) {
            rlen = snprintf(resp, sizeof(resp),
                "HTTP/1.1 302 Found\r\nLocation: /hello\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        } else if (strcmp(path, "/gzip") == 0 && argc > 2) {
            if (strstr(req, "Accept-Encoding: gzip") != NULL) {
                FILE *gf = fopen(argv[2], "rb");
                unsigned char gbuf[1024];
                size_t gn = gf ? fread(gbuf, 1, sizeof(gbuf), gf) : 0;
                if (gf) fclose(gf);
                rlen = snprintf(resp, sizeof(resp),
                    "HTTP/1.1 200 OK\r\nContent-Encoding: gzip\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n", gn);
                send_all(cfd, resp, (size_t)rlen);
                send_all(cfd, (const char *)gbuf, gn);
                close(cfd);
                continue;
            }
            rlen = snprintf(resp, sizeof(resp),
                "HTTP/1.1 200 OK\r\nContent-Length: 6\r\nConnection: close\r\n\r\nplain\n");
        } else if (strcmp(path, "/range") == 0) {
            const char *full = "0123456789abcdef\n";
            size_t flen = strlen(full);
            char *rp = strstr(req, "Range: bytes=");
            if (rp && rp < hdr_end) {
                long off = strtol(rp + 13, NULL, 10);
                if (off < 0) off = 0;
                if ((size_t)off < flen) {
                    size_t rem = flen - (size_t)off;
                    rlen = snprintf(resp, sizeof(resp),
                        "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes %ld-%zu/%zu\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s",
                        off, flen - 1, flen, rem, full + off);
                } else {
                    rlen = snprintf(resp, sizeof(resp),
                        "HTTP/1.1 416 Range Not Satisfiable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                }
            } else {
                rlen = snprintf(resp, sizeof(resp),
                    "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s", flen, full);
            }
        } else {
            rlen = snprintf(resp, sizeof(resp),
                "HTTP/1.1 404 Not Found\r\nContent-Length: 9\r\nConnection: close\r\n\r\nnot found");
        }
        send_all(cfd, resp, (size_t)rlen);
        close(cfd);
    }
    return 0;
}
