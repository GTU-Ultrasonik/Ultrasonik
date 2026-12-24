/* WebSocket protocol pieces; see wsproto.h. */
#include "wsproto.h"

#include <string.h>

/* ---------------------------------------------------------------- SHA-1 (FIPS 180-1) */

#define ROL(x, n) (((x) << (n)) | ((x) >> (32 - (n))))

static void sha1_block(uint32_t h[5], const uint8_t *p)
{
    uint32_t w[80];
    for (int i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[4 * i] << 24) | ((uint32_t)p[4 * i + 1] << 16) | ((uint32_t)p[4 * i + 2] << 8) | p[4 * i + 3];
    for (int i = 16; i < 80; i++) w[i] = ROL(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999u; }
        else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1u; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
        else { f = b ^ c ^ d; k = 0xCA62C1D6u; }
        uint32_t t = ROL(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = ROL(b, 30);
        b = a;
        a = t;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
}

void ws_sha1(const void *data, size_t n, uint8_t out[20])
{
    uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
    const uint8_t *p = (const uint8_t *)data;
    size_t full = n / 64;
    for (size_t i = 0; i < full; i++) sha1_block(h, p + 64 * i);
    uint8_t tail[128];
    size_t rem = n - full * 64;
    memcpy(tail, p + full * 64, rem);
    tail[rem] = 0x80;
    size_t tl = rem + 1 <= 56 ? 64 : 128;
    memset(tail + rem + 1, 0, tl - rem - 1);
    uint64_t bits = (uint64_t)n * 8;
    for (int i = 0; i < 8; i++) tail[tl - 1 - i] = (uint8_t)(bits >> (8 * i));
    sha1_block(h, tail);
    if (tl == 128) sha1_block(h, tail + 64);
    for (int i = 0; i < 5; i++) {
        out[4 * i] = (uint8_t)(h[i] >> 24);
        out[4 * i + 1] = (uint8_t)(h[i] >> 16);
        out[4 * i + 2] = (uint8_t)(h[i] >> 8);
        out[4 * i + 3] = (uint8_t)h[i];
    }
}

size_t ws_base64(const uint8_t *in, size_t n, char *out)
{
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t o = 0, i = 0;
    for (; i + 2 < n; i += 3) {
        uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1] << 8) | in[i + 2];
        out[o++] = T[v >> 18];
        out[o++] = T[(v >> 12) & 63];
        out[o++] = T[(v >> 6) & 63];
        out[o++] = T[v & 63];
    }
    if (i < n) {
        uint32_t v = (uint32_t)in[i] << 16;
        if (i + 1 < n) v |= (uint32_t)in[i + 1] << 8;
        out[o++] = T[v >> 18];
        out[o++] = T[(v >> 12) & 63];
        out[o++] = i + 1 < n ? T[(v >> 6) & 63] : '=';
        out[o++] = '=';
    }
    out[o] = '\0';
    return o;
}

void ws_accept_key(const char *client_key, size_t key_len, char out[32])
{
    static const char GUID[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    char buf[128];
    if (key_len > 64) key_len = 64;
    memcpy(buf, client_key, key_len);
    memcpy(buf + key_len, GUID, sizeof GUID - 1);
    uint8_t dig[20];
    ws_sha1(buf, key_len + sizeof GUID - 1, dig);
    ws_base64(dig, 20, out);
}

/* ---------------------------------------------------------------- frames */

size_t ws_frame_header(uint8_t *hdr, int opcode, uint64_t len, const uint8_t *mask)
{
    size_t n = 0;
    hdr[n++] = (uint8_t)(0x80 | (opcode & 0x0F));
    uint8_t mbit = mask ? 0x80 : 0;
    if (len < 126) {
        hdr[n++] = (uint8_t)(mbit | len);
    } else if (len <= 0xFFFF) {
        hdr[n++] = (uint8_t)(mbit | 126);
        hdr[n++] = (uint8_t)(len >> 8);
        hdr[n++] = (uint8_t)len;
    } else {
        hdr[n++] = (uint8_t)(mbit | 127);
        for (int i = 7; i >= 0; i--) hdr[n++] = (uint8_t)(len >> (8 * i));
    }
    if (mask) {
        memcpy(hdr + n, mask, 4);
        n += 4;
    }
    return n;
}

void ws_mask(uint8_t *data, size_t n, const uint8_t mask[4], size_t offset)
{
    for (size_t i = 0; i < n; i++) data[i] ^= mask[(i + offset) & 3];
}

long ws_parse_frame(uint8_t *buf, size_t n, ws_frame *f, uint64_t max_payload)
{
    if (n < 2) return 0;
    f->fin = (buf[0] & 0x80) != 0;
    f->opcode = buf[0] & 0x0F;
    if (buf[0] & 0x70) return -1; /* no extensions negotiated */
    int masked = (buf[1] & 0x80) != 0;
    uint64_t len = buf[1] & 0x7F;
    size_t pos = 2;
    if (len == 126) {
        if (n < 4) return 0;
        len = ((uint64_t)buf[2] << 8) | buf[3];
        pos = 4;
    } else if (len == 127) {
        if (n < 10) return 0;
        len = 0;
        for (int i = 0; i < 8; i++) len = (len << 8) | buf[2 + i];
        pos = 10;
    }
    if (len > max_payload) return -1;
    if (f->opcode >= 0x8 && (len > 125 || !f->fin)) return -1; /* control frames: short, unfragmented */
    uint8_t mask[4] = {0, 0, 0, 0};
    if (masked) {
        if (n < pos + 4) return 0;
        memcpy(mask, buf + pos, 4);
        pos += 4;
    }
    if (n < pos + len) return 0;
    f->payload = buf + pos;
    f->len = len;
    if (masked) ws_mask(f->payload, (size_t)len, mask, 0);
    return (long)(pos + len);
}
