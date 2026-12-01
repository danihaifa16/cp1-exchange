/*
 * protocol.c - encode/decode the 32-byte big-endian messages.
 *
 * Big-endian = most significant byte first: 0x11223344 is sent as
 * 11 22 33 44. A Mac stores it in memory as 44 33 22 11 (little-endian),
 * and the compiler adds padding inside structs, so we never send a struct:
 * we write each field byte by byte with shifts.
 */
#include "protocol.h"

#include <string.h>

/* Write a 32-bit value as 4 bytes, most significant first.
 * `value >> 24` moves the top byte to the bottom; the cast keeps only it. */
void put_u32(uint8_t *p, uint32_t value) {
    p[0] = (uint8_t)(value >> 24);
    p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)(value);
}

/* Read 4 bytes back. Each byte is widened to uint32_t BEFORE shifting:
 * `p[0] << 24` on a plain (int-promoted) byte >= 0x80 would overflow int. */
uint32_t get_u32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) |
           ((uint32_t)p[3]);
}

/* Is this one of the ten message letters? */
int msg_type_known(uint8_t type) {
    switch (type) {
    case MSG_LOGIN: case MSG_NEW_ORDER: case MSG_CANCEL: case MSG_ACK:
    case MSG_REJECT: case MSG_FILL: case MSG_CANCELLED: case MSG_SUBSCRIBE:
    case MSG_TRADE: case MSG_QUOTE:
        return 1;
    default:
        return 0;
    }
}

/* Fill `out` with the wire form of `msg`. */
void msg_encode(const Message *msg, uint8_t out[MSG_SIZE]) {
    memset(out, 0, MSG_SIZE);  /* unused fields and the reserved byte are 0 */
    out[OFF_TYPE] = msg->type;
    out[OFF_SIDE] = msg->side;
    out[OFF_FLAGS] = msg->flags;
    put_u32(out + OFF_ID, msg->id);
    /* Up to 8 symbol characters, stop at '\0'; the rest stays zero. */
    for (int i = 0; i < SYMBOL_LEN && msg->symbol[i] != '\0'; i++) {
        out[OFF_SYMBOL + i] = (uint8_t)msg->symbol[i];
    }
    put_u32(out + OFF_QTY, msg->qty);
    put_u32(out + OFF_PRICE, msg->price);
    put_u32(out + OFF_QTY2, msg->qty2);
    put_u32(out + OFF_PRICE2, msg->price2);
}

/* Fill `out` from the 32 wire bytes. */
int msg_decode(const uint8_t in[MSG_SIZE], Message *out) {
    out->type = in[OFF_TYPE];
    out->side = in[OFF_SIDE];
    out->flags = in[OFF_FLAGS];
    out->reserved = in[OFF_RESERVED];
    out->id = get_u32(in + OFF_ID);
    /* 8 bytes, then our own '\0' (the wire has none for an 8-char symbol). */
    memcpy(out->symbol, in + OFF_SYMBOL, SYMBOL_LEN);
    out->symbol[SYMBOL_LEN] = '\0';
    out->qty = get_u32(in + OFF_QTY);
    out->price = get_u32(in + OFF_PRICE);
    out->qty2 = get_u32(in + OFF_QTY2);
    out->price2 = get_u32(in + OFF_PRICE2);
    return msg_type_known(out->type) ? 0 : -1;
}

/* Readable name of a type letter. */
const char *msg_type_name(uint8_t type) {
    switch (type) {
    case MSG_LOGIN:     return "LOGIN";
    case MSG_NEW_ORDER: return "NEW_ORDER";
    case MSG_CANCEL:    return "CANCEL";
    case MSG_ACK:       return "ACK";
    case MSG_REJECT:    return "REJECT";
    case MSG_FILL:      return "FILL";
    case MSG_CANCELLED: return "CANCELLED";
    case MSG_SUBSCRIBE: return "SUBSCRIBE";
    case MSG_TRADE:     return "TRADE";
    case MSG_QUOTE:     return "QUOTE";
    default:            return "?";
    }
}
