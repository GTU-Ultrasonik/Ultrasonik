/*
 * WebSocket protocol pieces (RFC 6455), C99, no allocation: SHA-1 and base64 for the
 * opening handshake, frame header encoding, and an incremental frame parser that unmasks
 * in place. Used by the gateway (server side) and by watch / the tests (client side).
 */
#ifndef WSPROTO_H
#define WSPROTO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { WS_CONT = 0x0, WS_TEXT = 0x1, WS_BINARY = 0x2, WS_CLOSE = 0x8, WS_PING = 0x9, WS_PONG = 0xA };

void ws_sha1(const void *data, size_t n, uint8_t out[20]);
size_t ws_base64(const uint8_t *in, size_t n, char *out); /* out >= 4*ceil(n/3)+1 */
/* Sec-WebSocket-Accept for a client key (out >= 29 bytes). */
void ws_accept_key(const char *client_key, size_t key_len, char out[32]);

/* Writes a frame header (FIN set) into hdr (>= 14 bytes); returns its length. With a
 * non-NULL mask the header carries the 4 mask bytes (client frames); the caller then masks
 * the payload with ws_mask(). */
size_t ws_frame_header(uint8_t *hdr, int opcode, uint64_t len, const uint8_t *mask);
void ws_mask(uint8_t *data, size_t n, const uint8_t mask[4], size_t offset);

/* Parses one frame at buf[0..n). Returns the total frame length when complete (and fills
 * the fields; the payload is unmasked in place), 0 when more bytes are needed, -1 on a
 * protocol error. */
typedef struct {
    int fin;
    int opcode;
    uint8_t *payload;
    uint64_t len;
} ws_frame;
long ws_parse_frame(uint8_t *buf, size_t n, ws_frame *f, uint64_t max_payload);

#ifdef __cplusplus
}
#endif
#endif
