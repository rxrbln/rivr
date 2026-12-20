#!/bin/sh
# rivr - loopback SSH-2 + SCP test driver for tests/tools/scp.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
export LC_ALL=C

cat <<'EOF' > "$d/scpsrv.c"
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/param_build.h>
#include <openssl/rand.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

static uint32_t get_be32(const unsigned char *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void put_be32(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}

static uint64_t get_be64(const unsigned char *p) {
    return ((uint64_t)get_be32(p) << 32) | get_be32(p + 4);
}

static void put_be64(unsigned char *p, uint64_t v) {
    put_be32(p, (uint32_t)(v >> 32));
    put_be32(p + 4, (uint32_t)v);
}

static int write_all(int fd, const unsigned char *p, size_t n) {
    while (n > 0) {
        ssize_t r = write(fd, p, n);
        if (r <= 0) return 0;
        p += r;
        n -= (size_t)r;
    }
    return 1;
}

static int read_exact(int fd, unsigned char *p, size_t n) {
    while (n > 0) {
        ssize_t r = read(fd, p, n);
        if (r <= 0) return 0;
        p += r;
        n -= (size_t)r;
    }
    return 1;
}

typedef struct {
    unsigned char b[65536];
    size_t n;
} Buf;

static void b_u8(Buf *x, unsigned char v) { x->b[x->n++] = v; }
static void b_u32(Buf *x, uint32_t v) { put_be32(x->b + x->n, v); x->n += 4; }
static void b_bytes(Buf *x, const void *p, size_t n) { memcpy(x->b + x->n, p, n); x->n += n; }
static void b_str(Buf *x, const void *p, size_t n) { b_u32(x, (uint32_t)n); b_bytes(x, p, n); }
static void b_cstr(Buf *x, const char *s) { b_str(x, s, strlen(s)); }
static void b_mpint(Buf *x, const unsigned char *p, size_t n) {
    size_t off = 0;
    while (off < n && p[off] == 0) off++;
    if (off == n) { b_u32(x, 0); return; }
    int pad = (p[off] & 0x80) != 0;
    b_u32(x, (uint32_t)(n - off + (size_t)pad));
    if (pad) b_u8(x, 0);
    b_bytes(x, p + off, n - off);
}

typedef struct {
    const unsigned char *p;
    size_t n, pos;
} Rd;

static int r_u8(Rd *r, unsigned char *o) {
    if (r->pos + 1 > r->n) return 0;
    *o = r->p[r->pos++];
    return 1;
}
static int r_u32(Rd *r, uint32_t *o) {
    if (r->pos + 4 > r->n) return 0;
    *o = get_be32(r->p + r->pos);
    r->pos += 4;
    return 1;
}
static int r_str(Rd *r, const unsigned char **o, size_t *l) {
    uint32_t sz;
    if (!r_u32(r, &sz) || r->pos + sz > r->n) return 0;
    *o = r->p + r->pos;
    *l = sz;
    r->pos += sz;
    return 1;
}

typedef struct {
    int fd;
    int mode; // 1 = ctr, 2 = gcm
    int enc_active;
    uint32_t tx_seq, rx_seq;
    EVP_CIPHER_CTX *tx_ctr, *rx_ctr;
    unsigned char tx_key[16], rx_key[16];
    unsigned char tx_iv[16], rx_iv[16];
    unsigned char tx_mac[32], rx_mac[32];
    uint32_t c_chan, c_win, c_max, consumed;
    int eof_in;
    unsigned char rbuf[65536];
    size_t rpos, rlen;
} Conn;

static int send_pkt(Conn *c, const unsigned char *pl, size_t len) {
    size_t align = c->enc_active ? 16 : 8;
    size_t base = (c->enc_active && c->mode == 2) ? (1 + len) : (4 + 1 + len);
    size_t pad = align - (base % align);
    if (pad < 4) pad += align;
    size_t pkt_len = 1 + len + pad;

    unsigned char wire[65536];
    put_be32(wire, (uint32_t)pkt_len);
    wire[4] = (unsigned char)pad;
    memcpy(wire + 5, pl, len);
    RAND_bytes(wire + 5 + len, (int)pad);

    int ok = 0;
    if (!c->enc_active) {
        ok = write_all(c->fd, wire, 4 + pkt_len);
    } else if (c->mode == 1) {
        unsigned char seqb[4], mac[32];
        put_be32(seqb, c->tx_seq);
        unsigned char mac_in[65540];
        memcpy(mac_in, seqb, 4);
        memcpy(mac_in + 4, wire, 4 + pkt_len);
        unsigned int mlen = 32;
        HMAC(EVP_sha256(), c->tx_mac, 32, mac_in, 4 + 4 + pkt_len, mac, &mlen);
        int outl = 0;
        EVP_EncryptUpdate(c->tx_ctr, wire, &outl, wire, (int)(4 + pkt_len));
        memcpy(wire + 4 + pkt_len, mac, 32);
        ok = write_all(c->fd, wire, 4 + pkt_len + 32);
    } else {
        unsigned char ct[65536], tag[16];
        int outl = 0, finl = 0;
        EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
        EVP_EncryptInit_ex(ctx, EVP_aes_128_gcm(), NULL, NULL, NULL);
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, NULL);
        EVP_EncryptInit_ex(ctx, NULL, NULL, c->tx_key, c->tx_iv);
        EVP_EncryptUpdate(ctx, NULL, &outl, wire, 4);
        EVP_EncryptUpdate(ctx, ct, &outl, wire + 4, (int)pkt_len);
        EVP_EncryptFinal_ex(ctx, ct + outl, &finl);
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, 16, tag);
        EVP_CIPHER_CTX_free(ctx);
        put_be64(c->tx_iv + 4, get_be64(c->tx_iv + 4) + 1);
        ok = write_all(c->fd, wire, 4) && write_all(c->fd, ct, pkt_len) &&
             write_all(c->fd, tag, 16);
    }
    c->tx_seq++;
    return ok;
}

static int recv_pkt(Conn *c, Buf *out) {
    out->n = 0;
    unsigned char wire[65536];
    size_t pkt_len = 0, pad = 0;

    if (!c->enc_active) {
        if (!read_exact(c->fd, wire, 4)) return 0;
        pkt_len = get_be32(wire);
        if (pkt_len < 6 || pkt_len > sizeof(wire) - 4) return 0;
        if (!read_exact(c->fd, wire + 4, pkt_len)) return 0;
        pad = wire[4];
        if (pad < 4 || pad >= pkt_len) return 0;
        b_bytes(out, wire + 5, pkt_len - 1 - pad);
    } else if (c->mode == 1) {
        unsigned char first[16];
        int outl = 0;
        if (!read_exact(c->fd, first, 16)) return 0;
        EVP_DecryptUpdate(c->rx_ctr, wire, &outl, first, 16);
        pkt_len = get_be32(wire);
        if (pkt_len < 12 || pkt_len > sizeof(wire) - 4 || (4 + pkt_len) % 16 != 0) return 0;
        size_t total = 4 + pkt_len;
        if (total > 16) {
            unsigned char enc[65536];
            if (!read_exact(c->fd, enc, total - 16)) return 0;
            EVP_DecryptUpdate(c->rx_ctr, wire + 16, &outl, enc, (int)(total - 16));
        }
        unsigned char got_mac[32], exp_mac[32], seqb[4], mac_in[65540];
        if (!read_exact(c->fd, got_mac, 32)) return 0;
        put_be32(seqb, c->rx_seq);
        memcpy(mac_in, seqb, 4);
        memcpy(mac_in + 4, wire, total);
        unsigned int mlen = 32;
        HMAC(EVP_sha256(), c->rx_mac, 32, mac_in, 4 + total, exp_mac, &mlen);
        if (memcmp(got_mac, exp_mac, 32) != 0) return 0;
        pad = wire[4];
        if (pad < 4 || pad >= pkt_len) return 0;
        b_bytes(out, wire + 5, pkt_len - 1 - pad);
    } else {
        unsigned char aad[4], ct[65536], pt[65536], tag[16];
        if (!read_exact(c->fd, aad, 4)) return 0;
        pkt_len = get_be32(aad);
        if (pkt_len < 16 || pkt_len > sizeof(ct) || pkt_len % 16 != 0) return 0;
        if (!read_exact(c->fd, ct, pkt_len) || !read_exact(c->fd, tag, 16)) return 0;
        int outl = 0, finl = 0;
        EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
        EVP_DecryptInit_ex(ctx, EVP_aes_128_gcm(), NULL, NULL, NULL);
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, NULL);
        EVP_DecryptInit_ex(ctx, NULL, NULL, c->rx_key, c->rx_iv);
        EVP_DecryptUpdate(ctx, NULL, &outl, aad, 4);
        EVP_DecryptUpdate(ctx, pt, &outl, ct, (int)pkt_len);
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, 16, tag);
        int ok = EVP_DecryptFinal_ex(ctx, pt + outl, &finl);
        EVP_CIPHER_CTX_free(ctx);
        if (ok <= 0) return 0;
        put_be64(c->rx_iv + 4, get_be64(c->rx_iv + 4) + 1);
        pad = pt[0];
        if (pad < 4 || pad >= pkt_len) return 0;
        b_bytes(out, pt + 1, pkt_len - 1 - pad);
    }
    c->rx_seq++;
    return out->n > 0;
}

static void derive_key(const unsigned char *kmp, size_t klen, const unsigned char *h,
                       unsigned char letter, const unsigned char *sid,
                       unsigned char *out, size_t need) {
    unsigned char blk[32];
    unsigned int dlen = 32;
    EVP_MD_CTX *md = EVP_MD_CTX_new();
    EVP_DigestInit_ex(md, EVP_sha256(), NULL);
    EVP_DigestUpdate(md, kmp, klen);
    EVP_DigestUpdate(md, h, 32);
    EVP_DigestUpdate(md, &letter, 1);
    EVP_DigestUpdate(md, sid, 32);
    EVP_DigestFinal_ex(md, blk, &dlen);
    EVP_MD_CTX_free(md);
    memcpy(out, blk, need <= 32 ? need : 32);
}

static int chan_pump_one(Conn *c) {
    Buf pkt = {0};
    if (!recv_pkt(c, &pkt)) return 0;
    if (pkt.b[0] == 94) {
        Rd dr = {pkt.b + 1, pkt.n - 1, 0};
        uint32_t ch;
        const unsigned char *dp;
        size_t dl;
        if (r_u32(&dr, &ch) && r_str(&dr, &dp, &dl)) {
            if (dl > 0) {
                if (c->rpos > 0 && c->rlen == c->rpos) { c->rpos = 0; c->rlen = 0; }
                if (c->rlen + dl <= sizeof(c->rbuf)) {
                    memcpy(c->rbuf + c->rlen, dp, dl);
                    c->rlen += dl;
                }
            }
            c->consumed += (uint32_t)dl;
            if (c->consumed >= 32768) {
                Buf wa = {0};
                b_u8(&wa, 93);
                b_u32(&wa, c->c_chan);
                b_u32(&wa, c->consumed);
                send_pkt(c, wa.b, wa.n);
                c->consumed = 0;
            }
        }
    } else if (pkt.b[0] == 93) {
        Rd wr = {pkt.b + 1, pkt.n - 1, 0};
        uint32_t ch, add;
        if (r_u32(&wr, &ch) && r_u32(&wr, &add))
            c->c_win += add;
    } else if (pkt.b[0] == 96 || pkt.b[0] == 97) {
        c->eof_in = 1;
    }
    return 1;
}

static int chan_send(Conn *c, const void *data, size_t len) {
    const unsigned char *p = (const unsigned char *)data;
    size_t off = 0;
    while (off < len) {
        while (c->c_win == 0) {
            if (!chan_pump_one(c)) return 0;
        }
        size_t chunk = len - off;
        if (chunk > c->c_win) chunk = c->c_win;
        if (chunk > c->c_max) chunk = c->c_max;
        if (chunk > 16384) chunk = 16384;
        Buf d = {0};
        b_u8(&d, 94);
        b_u32(&d, c->c_chan);
        b_str(&d, p + off, chunk);
        if (!send_pkt(c, d.b, d.n)) return 0;
        c->c_win -= (uint32_t)chunk;
        off += chunk;
    }
    return 1;
}

static ssize_t chan_read(Conn *c, unsigned char *dst, size_t maxn) {
    while (c->rpos >= c->rlen) {
        c->rpos = 0;
        c->rlen = 0;
        if (c->eof_in) return 0;
        if (!chan_pump_one(c)) return -1;
    }
    size_t avail = c->rlen - c->rpos;
    size_t take = avail < maxn ? avail : maxn;
    memcpy(dst, c->rbuf + c->rpos, take);
    c->rpos += take;
    if (c->rpos >= c->rlen) { c->rpos = 0; c->rlen = 0; }
    return (ssize_t)take;
}

static int chan_read_byte(Conn *c, unsigned char *b) {
    return chan_read(c, b, 1) == 1;
}

static int chan_read_line(Conn *c, char *buf, size_t cap) {
    size_t n = 0;
    unsigned char ch;
    while (n + 1 < cap) {
        if (!chan_read_byte(c, &ch)) return 0;
        if (ch == '\n') { buf[n] = 0; return 1; }
        buf[n++] = (char)ch;
    }
    return 0;
}

static int scp_send_ack(Conn *c) {
    unsigned char z = 0;
    return chan_send(c, &z, 1);
}

static int scp_send_err(Conn *c, unsigned char code, const char *msg) {
    char buf[1024];
    int n = snprintf(buf, sizeof(buf), "%c%s\n", (char)code, msg);
    return chan_send(c, buf, (size_t)n);
}

static int scp_read_ack(Conn *c) {
    unsigned char b;
    if (!chan_read_byte(c, &b)) return 0;
    if (b == 0) return 1;
    if (b == 1 || b == 2) {
        char tmp[1024];
        chan_read_line(c, tmp, sizeof(tmp));
    }
    return 0;
}

static int scp_sink(Conn *c, const char *target, int target_is_dir, int depth) {
    int has_time = 0;
    long long mtime = 0, atime = 0;
    unsigned char buf[16384];

    for (;;) {
        unsigned char code;
        ssize_t r = chan_read(c, &code, 1);
        if (r < 0) return 0;
        if (r == 0) return depth == 0;
        if (code == 1 || code == 2) {
            char tmp[1024];
            chan_read_line(c, tmp, sizeof(tmp));
            return 0;
        }
        char line[2048];
        if (!chan_read_line(c, line, sizeof(line))) return 0;
        if (code == 'T') {
            long long mu = 0, au = 0;
            if (sscanf(line, "%lld %lld %lld %lld", &mtime, &mu, &atime, &au) != 4)
                return 0;
            has_time = 1;
            if (!scp_send_ack(c)) return 0;
        } else if (code == 'E') {
            if (!scp_send_ack(c)) return 0;
            return 1;
        } else if (code == 'D') {
            unsigned int mode = 0;
            unsigned long long sz = 0;
            char name[1024];
            if (sscanf(line, "%o %llu %1023[^\n]", &mode, &sz, name) != 3) return 0;
            char dest[2048];
            if (target_is_dir)
                snprintf(dest, sizeof(dest), "%s/%s", target, name);
            else
                snprintf(dest, sizeof(dest), "%s", target);
            if (mkdir(dest, mode & 07777) < 0 && errno != EEXIST) {
                scp_send_err(c, 1, "scp: mkdir failed");
                return 0;
            }
            int d_ht = has_time;
            long long d_mt = mtime;
            has_time = 0;
            if (!scp_send_ack(c)) return 0;
            if (!scp_sink(c, dest, 1, depth + 1)) return 0;
            chmod(dest, mode & 07777);
            if (d_ht) {
                struct timespec ts[2] = {{d_mt, 0}, {d_mt, 0}};
                utimensat(AT_FDCWD, dest, ts, 0);
            }
        } else if (code == 'C') {
            unsigned int mode = 0;
            unsigned long long sz = 0;
            char name[1024];
            if (sscanf(line, "%o %llu %1023[^\n]", &mode, &sz, name) != 3) return 0;
            char dest[2048];
            if (target_is_dir)
                snprintf(dest, sizeof(dest), "%s/%s", target, name);
            else
                snprintf(dest, sizeof(dest), "%s", target);
            int fd = open(dest, O_WRONLY | O_CREAT | O_TRUNC, mode & 07777);
            if (fd < 0) {
                scp_send_err(c, 1, "scp: open failed");
                return 0;
            }
            if (!scp_send_ack(c)) { close(fd); return 0; }
            unsigned long long rem = sz;
            while (rem > 0) {
                size_t want = rem > sizeof(buf) ? sizeof(buf) : (size_t)rem;
                ssize_t got = chan_read(c, buf, want);
                if (got <= 0) { close(fd); return 0; }
                if (!write_all(fd, buf, (size_t)got)) { close(fd); return 0; }
                rem -= (unsigned long long)got;
            }
            close(fd);
            if (!scp_read_ack(c)) return 0;
            chmod(dest, mode & 07777);
            if (has_time) {
                struct timespec ts[2] = {{mtime, 0}, {mtime, 0}};
                utimensat(AT_FDCWD, dest, ts, 0);
            }
            has_time = 0;
            if (!scp_send_ack(c)) return 0;
        } else {
            return 0;
        }
    }
}

static int scp_source_entry(Conn *c, const char *path, int recursive, int preserve) {
    struct stat st;
    if (stat(path, &st) < 0) {
        char msg[1024];
        snprintf(msg, sizeof(msg), "scp: %s: No such file or directory", path);
        scp_send_err(c, 1, msg);
        return 0;
    }
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;

    if (S_ISDIR(st.st_mode)) {
        if (!recursive) {
            scp_send_err(c, 1, "scp: not a regular file");
            return 0;
        }
        if (preserve) {
            char tbuf[128];
            int tn = snprintf(tbuf, sizeof(tbuf), "T%lld 0 %lld 0\n",
                              (long long)st.st_mtime, (long long)st.st_atime);
            if (!chan_send(c, tbuf, (size_t)tn) || !scp_read_ack(c)) return 0;
        }
        char dbuf[1024];
        int dn = snprintf(dbuf, sizeof(dbuf), "D%04o 0 %s\n", st.st_mode & 07777, base);
        if (!chan_send(c, dbuf, (size_t)dn) || !scp_read_ack(c)) return 0;

        DIR *dir = opendir(path);
        if (!dir) return 0;
        struct dirent *de;
        while ((de = readdir(dir)) != NULL) {
            if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
            char child[2048];
            snprintf(child, sizeof(child), "%s/%s", path, de->d_name);
            if (!scp_source_entry(c, child, recursive, preserve)) {
                closedir(dir);
                return 0;
            }
        }
        closedir(dir);
        if (!chan_send(c, "E\n", 2) || !scp_read_ack(c)) return 0;
        return 1;
    }

    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        scp_send_err(c, 1, "scp: open failed");
        return 0;
    }
    if (preserve) {
        char tbuf[128];
        int tn = snprintf(tbuf, sizeof(tbuf), "T%lld 0 %lld 0\n",
                          (long long)st.st_mtime, (long long)st.st_atime);
        if (!chan_send(c, tbuf, (size_t)tn) || !scp_read_ack(c)) { close(fd); return 0; }
    }
    char hdr[1024];
    int hn = snprintf(hdr, sizeof(hdr), "C%04o %llu %s\n",
                      st.st_mode & 07777, (unsigned long long)st.st_size, base);
    if (!chan_send(c, hdr, (size_t)hn) || !scp_read_ack(c)) { close(fd); return 0; }

    unsigned char buf[16384];
    unsigned long long rem = (unsigned long long)st.st_size;
    while (rem > 0) {
        size_t want = rem > sizeof(buf) ? sizeof(buf) : (size_t)rem;
        ssize_t nr = read(fd, buf, want);
        if (nr <= 0) { close(fd); return 0; }
        if (!chan_send(c, buf, (size_t)nr)) { close(fd); return 0; }
        rem -= (unsigned long long)nr;
    }
    close(fd);
    if (!scp_send_ack(c) || !scp_read_ack(c)) return 0;
    return 1;
}

static uint32_t handle_scp_cmd(Conn *c, const char *cmd) {
    int recursive = 0, preserve = 0, is_dir_flag = 0, mode_t = 0, mode_f = 0;
    char copy[2048];
    snprintf(copy, sizeof(copy), "%s", cmd);
    char *tok = strtok(copy, " ");
    if (!tok || strcmp(tok, "scp") != 0) return 1;
    const char *path = NULL;
    while ((tok = strtok(NULL, " ")) != NULL) {
        if (strcmp(tok, "-r") == 0) recursive = 1;
        else if (strcmp(tok, "-p") == 0) preserve = 1;
        else if (strcmp(tok, "-d") == 0) is_dir_flag = 1;
        else if (strcmp(tok, "-t") == 0) mode_t = 1;
        else if (strcmp(tok, "-f") == 0) mode_f = 1;
        else path = tok;
    }
    if (!path) return 1;

    if (mode_t) {
        struct stat st;
        int is_d = (stat(path, &st) == 0 && S_ISDIR(st.st_mode));
        if (is_dir_flag && !is_d) {
            scp_send_err(c, 1, "scp: target is not a directory");
            return 1;
        }
        if (!scp_send_ack(c)) return 1;
        return scp_sink(c, path, is_d, 0) ? 0 : 1;
    }
    if (mode_f) {
        if (!scp_read_ack(c)) return 1;
        if (strcmp(path, "/evil-traversal") == 0) {
            chan_send(c, "C0644 4 ../pwned\n", 17);
            scp_read_ack(c);
            return 1;
        }
        return scp_source_entry(c, path, recursive, preserve) ? 0 : 1;
    }
    return 1;
}

static void handle_client(int fd, int mode) {
    struct timeval tv = {5, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    Conn c;
    memset(&c, 0, sizeof(c));
    c.fd = fd;
    c.mode = mode;

    const char *sver = "SSH-2.0-rivr_scp_srv";
    write_all(fd, (const unsigned char *)sver, strlen(sver));
    write_all(fd, (const unsigned char *)"\r\n", 2);

    char cver[256];
    size_t clen = 0;
    while (clen + 1 < sizeof(cver)) {
        unsigned char ch;
        if (!read_exact(fd, &ch, 1)) return;
        if (ch == '\n') break;
        if (ch != '\r') cver[clen++] = (char)ch;
    }
    cver[clen] = 0;

    Buf is_buf = {0}, ic_buf = {0};
    b_u8(&is_buf, 20);
    unsigned char cookie[16];
    RAND_bytes(cookie, 16);
    b_bytes(&is_buf, cookie, 16);
    b_cstr(&is_buf, "ecdh-sha2-nistp256");
    b_cstr(&is_buf, "ecdsa-sha2-nistp256");
    const char *cipher = (mode == 2) ? "aes128-gcm@openssh.com" : "aes128-ctr";
    b_cstr(&is_buf, cipher);
    b_cstr(&is_buf, cipher);
    b_cstr(&is_buf, "hmac-sha2-256");
    b_cstr(&is_buf, "hmac-sha2-256");
    b_cstr(&is_buf, "none");
    b_cstr(&is_buf, "none");
    b_cstr(&is_buf, "");
    b_cstr(&is_buf, "");
    b_u8(&is_buf, 0);
    b_u32(&is_buf, 0);

    if (!send_pkt(&c, is_buf.b, is_buf.n)) return;
    if (!recv_pkt(&c, &ic_buf) || ic_buf.b[0] != 20) return;

    Buf pkt = {0};
    if (!recv_pkt(&c, &pkt) || pkt.b[0] != 30) return;
    Rd r = {pkt.b + 1, pkt.n - 1, 0};
    const unsigned char *qc = NULL;
    size_t qc_len = 0;
    if (!r_str(&r, &qc, &qc_len) || qc_len != 65) return;

    EVP_PKEY *skey = EVP_PKEY_Q_keygen(NULL, NULL, "EC", "P-256");
    unsigned char qs[65];
    size_t qs_len = sizeof(qs);
    if (!skey || !EVP_PKEY_get_octet_string_param(skey, OSSL_PKEY_PARAM_PUB_KEY, qs, sizeof(qs), &qs_len))
        return;

    OSSL_PARAM_BLD *bld = OSSL_PARAM_BLD_new();
    OSSL_PARAM_BLD_push_utf8_string(bld, OSSL_PKEY_PARAM_GROUP_NAME, "P-256", 0);
    OSSL_PARAM_BLD_push_octet_string(bld, OSSL_PKEY_PARAM_PUB_KEY, qc, qc_len);
    OSSL_PARAM *params = OSSL_PARAM_BLD_to_param(bld);
    EVP_PKEY_CTX *pctx = EVP_PKEY_CTX_new_from_name(NULL, "EC", NULL);
    EVP_PKEY *ckey = NULL;
    EVP_PKEY_fromdata_init(pctx);
    EVP_PKEY_fromdata(pctx, &ckey, EVP_PKEY_PUBLIC_KEY, params);
    EVP_PKEY_CTX_free(pctx);
    OSSL_PARAM_free(params);
    OSSL_PARAM_BLD_free(bld);
    if (!ckey) { EVP_PKEY_free(skey); return; }

    EVP_PKEY_CTX *dctx = EVP_PKEY_CTX_new(skey, NULL);
    unsigned char shared[32];
    size_t slen = sizeof(shared);
    EVP_PKEY_derive_init(dctx);
    EVP_PKEY_derive_set_peer(dctx, ckey);
    EVP_PKEY_derive(dctx, shared, &slen);
    EVP_PKEY_CTX_free(dctx);
    EVP_PKEY_free(ckey);
    EVP_PKEY_free(skey);
    if (slen != 32) return;

    EVP_PKEY *hkey = EVP_PKEY_Q_keygen(NULL, NULL, "EC", "P-256");
    unsigned char hpub[65];
    size_t hpub_len = sizeof(hpub);
    if (!hkey || !EVP_PKEY_get_octet_string_param(hkey, OSSL_PKEY_PARAM_PUB_KEY, hpub, sizeof(hpub), &hpub_len))
        return;
    Buf ks = {0}, sig = {0};
    b_cstr(&ks, "ecdsa-sha2-nistp256");
    b_cstr(&ks, "nistp256");
    b_str(&ks, hpub, hpub_len);

    Buf kmp = {0};
    b_mpint(&kmp, shared, 32);

    Buf h_in = {0};
    b_str(&h_in, cver, clen);
    b_cstr(&h_in, sver);
    b_str(&h_in, ic_buf.b, ic_buf.n);
    b_str(&h_in, is_buf.b, is_buf.n);
    b_str(&h_in, ks.b, ks.n);
    b_str(&h_in, qc, qc_len);
    b_str(&h_in, qs, qs_len);
    b_bytes(&h_in, kmp.b, kmp.n);

    unsigned char H[32];
    unsigned int hlen = 32;
    EVP_Digest(h_in.b, h_in.n, H, &hlen, EVP_sha256(), NULL);

    unsigned char der_sig[128];
    size_t der_len = sizeof(der_sig);
    EVP_MD_CTX *mctx = EVP_MD_CTX_new();
    EVP_DigestSignInit(mctx, NULL, EVP_sha256(), NULL, hkey);
    EVP_DigestSign(mctx, der_sig, &der_len, H, 32);
    EVP_MD_CTX_free(mctx);
    EVP_PKEY_free(hkey);
    size_t dpos = 2;
    if (der_sig[1] & 0x80) dpos += (der_sig[1] & 0x7f);
    size_t rlen = der_sig[dpos + 1];
    const unsigned char *rp = der_sig + dpos + 2;
    dpos += 2 + rlen;
    size_t slen2 = der_sig[dpos + 1];
    const unsigned char *sp = der_sig + dpos + 2;
    Buf sig_inner = {0};
    b_mpint(&sig_inner, rp, rlen);
    b_mpint(&sig_inner, sp, slen2);
    b_cstr(&sig, "ecdsa-sha2-nistp256");
    b_str(&sig, sig_inner.b, sig_inner.n);

    Buf reply = {0};
    b_u8(&reply, 31);
    b_str(&reply, ks.b, ks.n);
    b_str(&reply, qs, qs_len);
    b_str(&reply, sig.b, sig.n);
    if (!send_pkt(&c, reply.b, reply.n)) return;

    unsigned char nk = 21;
    if (!send_pkt(&c, &nk, 1)) return;
    if (!recv_pkt(&c, &pkt) || pkt.b[0] != 21) return;

    size_t ivlen = (mode == 2) ? 12 : 16;
    derive_key(kmp.b, kmp.n, H, 'A', H, c.rx_iv, ivlen);
    derive_key(kmp.b, kmp.n, H, 'B', H, c.tx_iv, ivlen);
    derive_key(kmp.b, kmp.n, H, 'C', H, c.rx_key, 16);
    derive_key(kmp.b, kmp.n, H, 'D', H, c.tx_key, 16);
    derive_key(kmp.b, kmp.n, H, 'E', H, c.rx_mac, 32);
    derive_key(kmp.b, kmp.n, H, 'F', H, c.tx_mac, 32);

    if (mode == 1) {
        c.tx_ctr = EVP_CIPHER_CTX_new();
        c.rx_ctr = EVP_CIPHER_CTX_new();
        EVP_EncryptInit_ex(c.tx_ctr, EVP_aes_128_ctr(), NULL, c.tx_key, c.tx_iv);
        EVP_DecryptInit_ex(c.rx_ctr, EVP_aes_128_ctr(), NULL, c.rx_key, c.rx_iv);
    }
    c.enc_active = 1;

    if (!recv_pkt(&c, &pkt) || pkt.b[0] != 5) goto done;
    Buf sa = {0};
    b_u8(&sa, 6);
    b_cstr(&sa, "ssh-userauth");
    if (!send_pkt(&c, sa.b, sa.n)) goto done;

    int authed = 0;
    while (!authed) {
        if (!recv_pkt(&c, &pkt) || pkt.b[0] != 50) goto done;
        Rd ar = {pkt.b + 1, pkt.n - 1, 0};
        const unsigned char *usr, *svc, *meth;
        size_t ulen, svclen, mlen;
        if (!r_str(&ar, &usr, &ulen) || !r_str(&ar, &svc, &svclen) || !r_str(&ar, &meth, &mlen))
            goto done;
        if (mlen == 8 && memcmp(meth, "password", 8) == 0) {
            unsigned char chg;
            const unsigned char *pw;
            size_t pwlen;
            if (!r_u8(&ar, &chg) || !r_str(&ar, &pw, &pwlen)) goto done;
            if (ulen == 5 && memcmp(usr, "alice", 5) == 0 &&
                pwlen == 6 && memcmp(pw, "s3cr3t", 6) == 0) {
                authed = 1;
            } else {
                Buf fail = {0};
                b_u8(&fail, 51);
                b_cstr(&fail, "password");
                b_u8(&fail, 0);
                if (!send_pkt(&c, fail.b, fail.n)) goto done;
            }
        } else {
            Buf fail = {0};
            b_u8(&fail, 51);
            b_cstr(&fail, "password");
            b_u8(&fail, 0);
            if (!send_pkt(&c, fail.b, fail.n)) goto done;
        }
    }

    unsigned char ok_msg = 52;
    if (!send_pkt(&c, &ok_msg, 1)) goto done;

    if (!recv_pkt(&c, &pkt) || pkt.b[0] != 90) goto done;
    Rd cr = {pkt.b + 1, pkt.n - 1, 0};
    const unsigned char *ctype;
    size_t ctlen;
    if (!r_str(&cr, &ctype, &ctlen) || !r_u32(&cr, &c.c_chan) ||
        !r_u32(&cr, &c.c_win) || !r_u32(&cr, &c.c_max))
        goto done;

    Buf conf = {0};
    b_u8(&conf, 91);
    b_u32(&conf, c.c_chan);
    b_u32(&conf, 7);
    b_u32(&conf, 65536);
    b_u32(&conf, 32768);
    if (!send_pkt(&c, conf.b, conf.n)) goto done;

    if (!recv_pkt(&c, &pkt) || pkt.b[0] != 98) goto done;
    Rd qr = {pkt.b + 1, pkt.n - 1, 0};
    uint32_t rchan = 0;
    const unsigned char *req, *cmd;
    size_t reqlen, cmdlen;
    unsigned char wr = 0;
    if (!r_u32(&qr, &rchan) || !r_str(&qr, &req, &reqlen) || !r_u8(&qr, &wr)) goto done;
    if (reqlen != 4 || memcmp(req, "exec", 4) != 0 || !r_str(&qr, &cmd, &cmdlen)) goto done;

    if (wr) {
        Buf cs = {0};
        b_u8(&cs, 99);
        b_u32(&cs, c.c_chan);
        if (!send_pkt(&c, cs.b, cs.n)) goto done;
    }

    char cmd_str[2048];
    if (cmdlen >= sizeof(cmd_str)) cmdlen = sizeof(cmd_str) - 1;
    memcpy(cmd_str, cmd, cmdlen);
    cmd_str[cmdlen] = 0;

    uint32_t exit_code = handle_scp_cmd(&c, cmd_str);

    Buf es = {0};
    b_u8(&es, 98);
    b_u32(&es, c.c_chan);
    b_cstr(&es, "exit-status");
    b_u8(&es, 0);
    b_u32(&es, exit_code);
    send_pkt(&c, es.b, es.n);

    Buf eof = {0};
    b_u8(&eof, 96);
    b_u32(&eof, c.c_chan);
    send_pkt(&c, eof.b, eof.n);

    Buf cl = {0};
    b_u8(&cl, 97);
    b_u32(&cl, c.c_chan);
    send_pkt(&c, cl.b, cl.n);

    while (recv_pkt(&c, &pkt)) {
        if (pkt.b[0] == 97) break;
    }

done:
    if (c.tx_ctr) EVP_CIPHER_CTX_free(c.tx_ctr);
    if (c.rx_ctr) EVP_CIPHER_CTX_free(c.rx_ctr);
}

static int bind_loopback(int *port_out) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) < 0) return -1;
    if (listen(fd, 16) < 0) return -1;
    socklen_t alen = sizeof(a);
    getsockname(fd, (struct sockaddr *)&a, &alen);
    *port_out = ntohs(a.sin_port);
    return fd;
}

int main(int argc, char **argv) {
    if (argc < 2) return 1;
    int ctr_port = 0, gcm_port = 0, dead_port = 0;
    int ctr_fd = bind_loopback(&ctr_port);
    int gcm_fd = bind_loopback(&gcm_port);
    int dead_fd = bind_loopback(&dead_port);
    if (ctr_fd < 0 || gcm_fd < 0 || dead_fd < 0) return 1;
    close(dead_fd);

    FILE *pf = fopen(argv[1], "w");
    if (!pf) return 1;
    fprintf(pf, "%d %d %d\n", ctr_port, gcm_port, dead_port);
    fclose(pf);

    struct pollfd pfds[2] = {
        { .fd = ctr_fd, .events = POLLIN },
        { .fd = gcm_fd, .events = POLLIN },
    };
    while (poll(pfds, 2, -1) > 0) {
        if (pfds[0].revents & POLLIN) {
            int cfd = accept(ctr_fd, NULL, NULL);
            if (cfd >= 0) { handle_client(cfd, 1); close(cfd); }
        }
        if (pfds[1].revents & POLLIN) {
            int cfd = accept(gcm_fd, NULL, NULL);
            if (cfd >= 0) { handle_client(cfd, 2); close(cfd); }
        }
    }
    return 0;
}
EOF

cc -O2 "$d/scpsrv.c" -lcrypto -o "$d/scpsrv" || exit 1
"$d/scpsrv" "$d/ports" &
PID=$!
trap 'kill $PID 2>/dev/null; wait $PID 2>/dev/null; rm -rf "$d"' EXIT

i=0
while [ ! -s "$d/ports" ]; do
    [ $i -ge 50 ] && exit 1
    sleep 0.05
    i=$((i + 1))
done
read CTR_PORT GCM_PORT DEAD_PORT < "$d/ports"
[ -n "$CTR_PORT" ] && [ -n "$GCM_PORT" ] && [ -n "$DEAD_PORT" ] || exit 1

mkdir -p "$d/local" "$d/remote" "$d/down" "$d/multi"

# Prepare test fixtures
printf 'hello scp world\nline 2\n' > "$d/local/small.txt"
awk 'BEGIN { for (i = 0; i < 300000; i++) printf "%c", (i * 73 + 19) % 256 }' > "$d/local/big.bin"
printf 'colon in local path\n' > "$d/local/a:b.txt"

mkdir -p "$d/local/tree/sub/deep"
printf 'root file\n' > "$d/local/tree/root.txt"
printf 'sub file\n' > "$d/local/tree/sub/mid.txt"
printf 'deep file\n' > "$d/local/tree/sub/deep/leaf.txt"

printf 'preserved content\n' > "$d/local/pres.txt"
chmod 0751 "$d/local/pres.txt"
touch -d '@1700000000' "$d/local/pres.txt"

run() {
    label=$1
    shift
    printf '== %s\n' "$label"
    $PROG "$@" < /dev/null > "$d/out" 2> "$d/err"
    echo "-- exit $?"
    cat "$d/out"
    sed "s|port $DEAD_PORT:|port PORT:|g; s|$d|TMP|g; s/^/E: /" "$d/err"
}

# 1. Single small file upload (CTR) & download (GCM)
SSHPASS=s3cr3t run "upload small" -P "$CTR_PORT" "$d/local/small.txt" "alice@127.0.0.1:$d/remote/small.txt"
cmp -s "$d/local/small.txt" "$d/remote/small.txt" && echo "cmp upload small: ok" || echo "cmp upload small: FAIL"

SSHPASS=s3cr3t run "download small" -P "$GCM_PORT" "alice@127.0.0.1:$d/remote/small.txt" "$d/down/small.txt"
cmp -s "$d/local/small.txt" "$d/down/small.txt" && echo "cmp download small: ok" || echo "cmp download small: FAIL"

# 2. Large binary (> 64 KiB, exercises WINDOW_ADJUST in both directions)
SSHPASS=s3cr3t run "upload big 300k" -P "$CTR_PORT" "$d/local/big.bin" "alice@127.0.0.1:$d/remote/big.bin"
cmp -s "$d/local/big.bin" "$d/remote/big.bin" && echo "cmp upload big: ok" || echo "cmp upload big: FAIL"

SSHPASS=s3cr3t run "download big 300k" -P "$GCM_PORT" "alice@127.0.0.1:$d/remote/big.bin" "$d/down/big.bin"
cmp -s "$d/local/big.bin" "$d/down/big.bin" && echo "cmp download big: ok" || echo "cmp download big: FAIL"

# 3. Local path with '/' before ':' disambiguation
SSHPASS=s3cr3t run "local colon path" -P "$CTR_PORT" "$d/local/a:b.txt" "alice@127.0.0.1:$d/remote/colon.txt"
cmp -s "$d/local/a:b.txt" "$d/remote/colon.txt" && echo "cmp colon: ok" || echo "cmp colon: FAIL"

# 4. Multi-source upload into remote directory (-d)
SSHPASS=s3cr3t run "multi upload" -P "$CTR_PORT" "$d/local/small.txt" "$d/local/a:b.txt" "alice@127.0.0.1:$d/multi"
cmp -s "$d/local/small.txt" "$d/multi/small.txt" && cmp -s "$d/local/a:b.txt" "$d/multi/a:b.txt" && echo "cmp multi: ok" || echo "cmp multi: FAIL"

# 5. Recursive directory upload & download (-r)
SSHPASS=s3cr3t run "upload recursive" -P "$CTR_PORT" -r "$d/local/tree" "alice@127.0.0.1:$d/remote/tree"
cmp -s "$d/local/tree/root.txt" "$d/remote/tree/root.txt" &&
cmp -s "$d/local/tree/sub/mid.txt" "$d/remote/tree/sub/mid.txt" &&
cmp -s "$d/local/tree/sub/deep/leaf.txt" "$d/remote/tree/sub/deep/leaf.txt" &&
echo "cmp upload tree: ok" || echo "cmp upload tree: FAIL"

SSHPASS=s3cr3t run "download recursive" -P "$GCM_PORT" -r "alice@127.0.0.1:$d/remote/tree" "$d/down/tree"
cmp -s "$d/local/tree/root.txt" "$d/down/tree/root.txt" &&
cmp -s "$d/local/tree/sub/mid.txt" "$d/down/tree/sub/mid.txt" &&
cmp -s "$d/local/tree/sub/deep/leaf.txt" "$d/down/tree/sub/deep/leaf.txt" &&
echo "cmp download tree: ok" || echo "cmp download tree: FAIL"

# 6. Preserve mode and mtime (-p)
SSHPASS=s3cr3t run "upload preserve" -P "$CTR_PORT" -p "$d/local/pres.txt" "alice@127.0.0.1:$d/remote/pres.txt"
printf 'remote pres: %s\n' "$(stat -c '%a %Y' "$d/remote/pres.txt")"

SSHPASS=s3cr3t run "download preserve" -P "$GCM_PORT" -p "alice@127.0.0.1:$d/remote/pres.txt" "$d/down/pres.txt"
printf 'down pres: %s\n' "$(stat -c '%a %Y' "$d/down/pres.txt")"

# 7. Remote errors & path traversal rejection
SSHPASS=s3cr3t run "remote missing file" -P "$CTR_PORT" "alice@127.0.0.1:$d/remote/no-such-file" "$d/down/nope"
SSHPASS=s3cr3t run "path traversal blocked" -P "$CTR_PORT" "alice@127.0.0.1:/evil-traversal" "$d/down"
[ ! -e "$d/pwned" ] && echo "no traversal file: ok" || echo "no traversal file: FAIL"
SSHPASS=s3cr3t run "dir without -r" -P "$CTR_PORT" "$d/local/tree" "alice@127.0.0.1:$d/remote/nope"

# 8. CLI error cases
run "help" --help
run "missing operand" "$d/local/small.txt"
run "invalid port" -P 0 "$d/local/small.txt" "alice@127.0.0.1:/tmp/x"
run "local to local" "$d/local/small.txt" "$d/down/local-copy"
run "remote to remote" "alice@127.0.0.1:/a" "alice@127.0.0.1:/b"
SSHPASS=s3cr3t run "connection refused" -P "$DEAD_PORT" "$d/local/small.txt" "alice@127.0.0.1:/tmp/x"
