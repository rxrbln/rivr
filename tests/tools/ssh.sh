#!/bin/sh
# rivr - loopback SSH-2 (RFC 4251-4254/5656/5647) test driver for tests/tools/ssh.rv
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
d=$1
mkdir -p "$d" || exit 1
export LC_ALL=C

cat <<'EOF' > "$d/sshsrv.c"
#include <arpa/inet.h>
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
#include <sys/time.h>
#include <unistd.h>

#define MAX_PKT (256 * 1024)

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
    int mode; // 0 = none, 1 = ctr, 2 = gcm
    int enc_active;
    uint32_t tx_seq, rx_seq;
    EVP_CIPHER_CTX *tx_ctr, *rx_ctr;
    unsigned char tx_key[16], rx_key[16];
    unsigned char tx_iv[16], rx_iv[16];
    unsigned char tx_mac[32], rx_mac[32];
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

static void handle_client(int fd, int mode) {
    struct timeval tv = {5, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    Conn c;
    memset(&c, 0, sizeof(c));
    c.fd = fd;
    c.mode = mode;

    // 1. Banner exchange (include a pre-banner line to test skipping)
    const char *sver = "SSH-2.0-rivr_test_srv";
    write_all(fd, (const unsigned char *)"Pre-banner notice\r\n", 19);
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

    // 2. KEXINIT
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

    // 3. ECDH P-256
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

    // Real P-256 host key blob and signature (RFC 5656)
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

    // Derive keys: server RX = client TX (A, C, E), server TX = client RX (B, D, F)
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

    // Send EXT_INFO (7) and IGNORE (2) to verify client skips them
    Buf ext = {0};
    b_u8(&ext, 7);
    b_u32(&ext, 0);
    if (!send_pkt(&c, ext.b, ext.n)) goto done;
    Buf ign = {0};
    b_u8(&ign, 2);
    b_cstr(&ign, "ignore-me");
    if (!send_pkt(&c, ign.b, ign.n)) goto done;

    // 4. Service request
    if (!recv_pkt(&c, &pkt) || pkt.b[0] != 5) goto done;
    Buf sa = {0};
    b_u8(&sa, 6);
    b_cstr(&sa, "ssh-userauth");
    if (!send_pkt(&c, sa.b, sa.n)) goto done;

    // 5. Userauth loop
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
            } else if (ulen == 10 && memcmp(usr, "banneruser", 10) == 0 &&
                pwlen == 6 && memcmp(pw, "s3cr3t", 6) == 0) {
                Buf bn = {0};
                b_u8(&bn, 53);
                b_cstr(&bn, "Welcome banner\n");
                b_cstr(&bn, "");
                if (!send_pkt(&c, bn.b, bn.n)) goto done;
                authed = 1;
            } else if (ulen == 7 && memcmp(usr, "kbduser", 7) == 0) {
                Buf fail = {0};
                b_u8(&fail, 51);
                b_cstr(&fail, "keyboard-interactive");
                b_u8(&fail, 0);
                if (!send_pkt(&c, fail.b, fail.n)) goto done;
                continue;
            } else {
                Buf fail = {0};
                b_u8(&fail, 51);
                b_cstr(&fail, "password");
                b_u8(&fail, 0);
                if (!send_pkt(&c, fail.b, fail.n)) goto done;
                continue;
            }
        } else if (mlen == 20 && memcmp(meth, "keyboard-interactive", 20) == 0) {
            Buf ireq = {0};
            b_u8(&ireq, 60);
            b_cstr(&ireq, "");
            b_cstr(&ireq, "");
            b_cstr(&ireq, "");
            b_u32(&ireq, 1);
            b_cstr(&ireq, "Password: ");
            b_u8(&ireq, 0);
            if (!send_pkt(&c, ireq.b, ireq.n)) goto done;
            if (!recv_pkt(&c, &pkt) || pkt.b[0] != 61) goto done;
            Rd ir = {pkt.b + 1, pkt.n - 1, 0};
            uint32_t np = 0;
            const unsigned char *resp;
            size_t rlen;
            if (!r_u32(&ir, &np) || np != 1 || !r_str(&ir, &resp, &rlen)) goto done;
            if (rlen == 6 && memcmp(resp, "s3cr3t", 6) == 0) {
                authed = 1;
            } else {
                Buf fail = {0};
                b_u8(&fail, 51);
                b_cstr(&fail, "keyboard-interactive");
                b_u8(&fail, 0);
                if (!send_pkt(&c, fail.b, fail.n)) goto done;
                continue;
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

    // Send GLOBAL_REQUEST with want_reply=1; expect REQUEST_FAILURE (82)
    Buf gr = {0};
    b_u8(&gr, 80);
    b_cstr(&gr, "hostkeys-00@openssh.com");
    b_u8(&gr, 1);
    if (!send_pkt(&c, gr.b, gr.n)) goto done;

    // 6. Channel open (skip REQUEST_FAILURE 82)
    uint32_t c_chan = 0;
    while (1) {
        if (!recv_pkt(&c, &pkt)) goto done;
        if (pkt.b[0] == 82) continue;
        if (pkt.b[0] != 90) goto done;
        Rd cr = {pkt.b + 1, pkt.n - 1, 0};
        const unsigned char *ctype;
        size_t ctlen;
        if (!r_str(&cr, &ctype, &ctlen) || !r_u32(&cr, &c_chan)) goto done;
        break;
    }

    Buf conf = {0};
    b_u8(&conf, 91);
    b_u32(&conf, c_chan);
    b_u32(&conf, 7);
    b_u32(&conf, 65536);
    b_u32(&conf, 32768);
    if (!send_pkt(&c, conf.b, conf.n)) goto done;

    // 7. Channel request (exec; skip any delayed REQUEST_FAILURE 82)
    while (1) {
        if (!recv_pkt(&c, &pkt)) goto done;
        if (pkt.b[0] == 82) continue;
        break;
    }
    if (pkt.b[0] != 98) goto done;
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
        b_u32(&cs, c_chan);
        if (!send_pkt(&c, cs.b, cs.n)) goto done;
    }

    uint32_t exit_code = 0;
    if (cmdlen == 5 && memcmp(cmd, "hello", 5) == 0) {
        Buf d1 = {0};
        b_u8(&d1, 94);
        b_u32(&d1, c_chan);
        b_cstr(&d1, "hello from ssh\n");
        send_pkt(&c, d1.b, d1.n);

        Buf d2 = {0};
        b_u8(&d2, 95);
        b_u32(&d2, c_chan);
        b_u32(&d2, 1);
        b_cstr(&d2, "stderr line\n");
        send_pkt(&c, d2.b, d2.n);
    } else if (cmdlen == 6 && memcmp(cmd, "fail42", 6) == 0) {
        Buf d1 = {0};
        b_u8(&d1, 94);
        b_u32(&d1, c_chan);
        b_cstr(&d1, "failing\n");
        send_pkt(&c, d1.b, d1.n);
        exit_code = 42;
    } else if (cmdlen == 10 && memcmp(cmd, "echo-stdin", 10) == 0) {
        Buf acc = {0};
        b_bytes(&acc, "STDIN:", 6);
        while (recv_pkt(&c, &pkt)) {
            if (pkt.b[0] == 94) {
                Rd dr = {pkt.b + 1, pkt.n - 1, 0};
                uint32_t ch;
                const unsigned char *dp;
                size_t dl;
                if (r_u32(&dr, &ch) && r_str(&dr, &dp, &dl))
                    b_bytes(&acc, dp, dl);
            } else if (pkt.b[0] == 96) {
                break;
            }
        }
        Buf d1 = {0};
        b_u8(&d1, 94);
        b_u32(&d1, c_chan);
        b_str(&d1, acc.b, acc.n);
        send_pkt(&c, d1.b, d1.n);
    } else if (cmdlen == 7 && memcmp(cmd, "forward", 7) == 0) {
        // One connection is refused and one echoed, until both are done.
        uint32_t echo = 0;
        int refused = 0, closed = 0;
        while ((!refused || !closed) && recv_pkt(&c, &pkt)) {
            Rd fr = {pkt.b + 1, pkt.n - 1, 0};
            Buf a = {0};
            if (pkt.b[0] == 90) {
                const unsigned char *type, *host, *from;
                size_t tl, hl, fl;
                uint32_t id, win, max, port, fport;
                if (!r_str(&fr, &type, &tl) || !r_u32(&fr, &id) || !r_u32(&fr, &win) || !r_u32(&fr, &max) ||
                    !r_str(&fr, &host, &hl) || !r_u32(&fr, &port) || !r_str(&fr, &from, &fl) || !r_u32(&fr, &fport)) goto done;
                printf("%.*s %.*s %u from %.*s%s\n", (int)tl, type, (int)hl, host, port, (int)fl, from, fport ? "" : " port 0");
                fflush(stdout);
                if (port != 7) {
                    refused = 1;
                    b_u8(&a, 92);
                    b_u32(&a, id);
                    b_u32(&a, 2);
                    b_cstr(&a, "refused");
                    b_cstr(&a, "");
                } else {
                    echo = id;
                    b_u8(&a, 91);
                    b_u32(&a, id);
                    b_u32(&a, 40);
                    b_u32(&a, 5); // a small window, which each answer opens again
                    b_u32(&a, 32768);
                }
                send_pkt(&c, a.b, a.n);
                continue;
            }
            uint32_t ch;
            if (!r_u32(&fr, &ch) || ch != 40) continue;
            if (pkt.b[0] == 94) {
                const unsigned char *dp;
                size_t dl;
                if (!r_str(&fr, &dp, &dl) || dl > 5) goto done;
                b_u8(&a, 94);
                b_u32(&a, echo);
                b_str(&a, dp, dl);
                send_pkt(&c, a.b, a.n);
                Buf w = {0};
                b_u8(&w, 93);
                b_u32(&w, echo);
                b_u32(&w, (uint32_t)dl);
                send_pkt(&c, w.b, w.n);
            } else if (pkt.b[0] == 96 || pkt.b[0] == 97) {
                closed = pkt.b[0] == 97;
                b_u8(&a, closed ? 97 : 96);
                b_u32(&a, echo);
                send_pkt(&c, a.b, a.n);
            }
        }
    } else {
        Buf d1 = {0};
        b_u8(&d1, 94);
        b_u32(&d1, c_chan);
        Buf msg = {0};
        b_bytes(&msg, "CMD:", 4);
        b_bytes(&msg, cmd, cmdlen);
        b_u8(&msg, '\n');
        b_str(&d1, msg.b, msg.n);
        send_pkt(&c, d1.b, d1.n);
    }

    Buf es = {0};
    b_u8(&es, 98);
    b_u32(&es, c_chan);
    b_cstr(&es, "exit-status");
    b_u8(&es, 0);
    b_u32(&es, exit_code);
    send_pkt(&c, es.b, es.n);

    Buf eof = {0};
    b_u8(&eof, 96);
    b_u32(&eof, c_chan);
    send_pkt(&c, eof.b, eof.n);

    Buf cl = {0};
    b_u8(&cl, 97);
    b_u32(&cl, c_chan);
    send_pkt(&c, cl.b, cl.n);

    // wait for client's CHANNEL_CLOSE before closing socket (RFC 4254 section 5.3)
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
    int ctr_port = 0, gcm_port = 0, dead_port = 0, echo_port = 0, refuse_port = 0;
    int ctr_fd = bind_loopback(&ctr_port);
    int gcm_fd = bind_loopback(&gcm_port);
    int dead_fd = bind_loopback(&dead_port);
    int echo_fd = bind_loopback(&echo_port), refuse_fd = bind_loopback(&refuse_port);
    if (ctr_fd < 0 || gcm_fd < 0 || dead_fd < 0 || echo_fd < 0 || refuse_fd < 0) return 1;
    close(dead_fd);
    close(echo_fd);
    close(refuse_fd);

    FILE *pf = fopen(argv[1], "w");
    if (!pf) return 1;
    fprintf(pf, "%d %d %d %d %d\n", ctr_port, gcm_port, dead_port, echo_port, refuse_port);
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

cat <<'EOF' > "$d/client.c"
// connects to the port, sends the text and prints what comes back until the other side ends
#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

int main(int argc, char **argv) {
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(atoi(argv[1])), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    int fd = -1;
    for (int i = 0; i < 200; i++) {
        fd = socket(AF_INET, SOCK_STREAM, 0);
        if (connect(fd, (struct sockaddr *)&a, sizeof(a)) == 0) break;
        close(fd);
        fd = -1;
        usleep(50000);
    }
    if (fd < 0 || argc < 3) return 1;
    if (write(fd, argv[2], strlen(argv[2])) < 0) return 1;
    shutdown(fd, SHUT_WR);
    char b[256];
    printf("got \"");
    for (ssize_t n; (n = read(fd, b, sizeof(b))) > 0;) printf("%.*s", (int)n, b);
    printf("\"\n");
    return 0;
}
EOF
cc -O2 "$d/sshsrv.c" -lcrypto -o "$d/sshsrv" && cc -O2 "$d/client.c" -o "$d/client" || exit 1
"$d/sshsrv" "$d/ports" > "$d/srvout" &
PID=$!
trap 'kill $PID 2>/dev/null; wait $PID 2>/dev/null; rm -rf "$d"' EXIT

i=0
while [ ! -s "$d/ports" ]; do
    [ $i -ge 50 ] && exit 1
    sleep 0.05
    i=$((i + 1))
done
read CTR_PORT GCM_PORT DEAD_PORT ECHO_PORT REFUSE_PORT < "$d/ports"
[ -n "$CTR_PORT" ] && [ -n "$GCM_PORT" ] && [ -n "$DEAD_PORT" ] || exit 1

run() {
    label=$1
    shift
    printf '== %s\n' "$label"
    $PROG "$@" < /dev/null > "$d/out" 2> "$d/err"
    echo "-- exit $?"
    cat "$d/out"
    sed "s|port $DEAD_PORT:|port PORT:|g; s/^/E: /" "$d/err"
}

SSHPASS=s3cr3t run "ctr exec stdout stderr" -p "$CTR_PORT" alice@127.0.0.1 hello
SSHPASS=s3cr3t run "ctr exit status 42" -p "$CTR_PORT" -l alice 127.0.0.1 fail42
SSHPASS=s3cr3t run "ctr remote flags" -p "$CTR_PORT" alice@127.0.0.1 flags -a --long

printf '== ctr stdin piping\n'
printf 'line1\nline2\n' | SSHPASS=s3cr3t $PROG -p "$CTR_PORT" alice@127.0.0.1 echo-stdin > "$d/out" 2> "$d/err"
echo "-- exit $?"
cat "$d/out"
sed "s/^/E: /" "$d/err"

SSHPASS=s3cr3t run "gcm exec stdout stderr" -p "$GCM_PORT" alice@127.0.0.1 hello
SSHPASS=s3cr3t run "gcm exit status 42" -p "$GCM_PORT" alice@127.0.0.1 fail42
SSHPASS=s3cr3t run "kbd-interactive auth" -p "$GCM_PORT" kbduser@127.0.0.1 hello
SSHPASS=s3cr3t run "banner without -q" -p "$CTR_PORT" banneruser@127.0.0.1 hello
SSHPASS=s3cr3t run "banner suppressed with -q" -q -p "$CTR_PORT" banneruser@127.0.0.1 hello
SSHPASS=wrong run "auth failure" -p "$CTR_PORT" alice@127.0.0.1 hello

printf '== local forwarding\n'
SSHPASS=s3cr3t timeout 60 $PROG -L "$ECHO_PORT:echo.example:7" -L "[127.0.0.1]:$REFUSE_PORT:[::1]:9" -p "$CTR_PORT" \
    alice@127.0.0.1 forward < /dev/null > "$d/out" 2> "$d/err" &
FWD=$!
"$d/client" "$REFUSE_PORT" x
"$d/client" "$ECHO_PORT" "text longer than the window"
wait $FWD
echo "-- exit $?"
cat "$d/srvout"
sed "s/^/E: /" "$d/err"

for spec in 80 80:host 0:host:80 80:host:65536 80::80 "[::1:80:host:80" 1:2:3:4:5; do run "invalid forwarding" -L $spec alice@127.0.0.1; done
run "help" --help
run "missing host"
run "invalid port" -p 0 alice@127.0.0.1
run "connection refused" -p "$DEAD_PORT" alice@127.0.0.1
