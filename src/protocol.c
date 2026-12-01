/*
 * protocol.c - encode/decode the 32-byte big-endian messages.
 *
 * Big-endian means "most significant byte first". The number 0x11223344
 * is sent as the bytes 11 22 33 44. Your Mac stores it in memory as
 * 44 33 22 11 (little-endian), which is why we never copy the struct
 * straight onto the network: we build the bytes ourselves with shifts.
 */
#include "protocol.h"

#include <string.h>

/* Write a 32-bit value as 4 bytes, most significant first.
 * `value >> 24` moves the top byte down to the bottom; casting to
 * uint8_t keeps only that bottom byte. */
void put_u32(uint8_t *p, uint32_t value) {
    p[0] = (uint8_t)(value >> 24);
    p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)(value);
}

/* Write a 64-bit value as 8 bytes, most significant first.
 * Loop version of put_u32: byte i gets bits (56 - 8*i) .. (63 - 8*i). */
void put_u64(uint8_t *p, uint64_t value) {
    for (int i = 0; i < 8; i++) {
        p[i] = (uint8_t)(value >> (56 - 8 * i));
    }
}

/* Read 4 bytes (most significant first) back into a 32-bit value.
 * Each byte is first widened to uint32_t, otherwise `p[0] << 24`
 * would be computed as a (signed) int and could overflow. */
uint32_t get_u32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) |
           ((uint32_t)p[3]);
}

/* Read 8 bytes (most significant first) back into a 64-bit value.
 * Start from 0, and for each byte: shift what we have left by 8 bits
 * to make room, then OR the new byte into the bottom. */
uint64_t get_u64(const uint8_t *p) {
    uint64_t value = 0;
    for (int i = 0; i < 8; i++) {
        value = (value << 8) | (uint64_t)p[i];
    }
    return value;
}

/* Fill `out` with the 32-byte wire form of `msg`. */
void msg_encode(const Message *msg, uint8_t out[MSG_SIZE]) {
    memset(out, 0, MSG_SIZE);            /* every unused byte is 0 */
    out[OFF_TYPE] = msg->type;           /* single bytes: no endianness */
    out[OFF_SIDE] = msg->side;
    out[OFF_FLAGS] = msg->flags;
    out[OFF_REASON] = msg->reason;
    /* Copy at most 8 symbol characters; stop at the '\0'.
     * The rest of the 8 bytes stay 0 thanks to the memset. */
    for (int i = 0; i < SYMBOL_LEN && msg->symbol[i] != '\0'; i++) {
        out[OFF_SYMBOL + i] = (uint8_t)msg->symbol[i];
    }
    put_u64(out + OFF_ORDER_ID, msg->order_id);
    put_u32(out + OFF_PRICE, msg->price);
    put_u32(out + OFF_QTY, msg->qty);
    put_u32(out + OFF_AUX, msg->aux);
}

/* Fill `out` from the 32 wire bytes in `in`.
 * Returns 0 if the type is known, -1 otherwise. */
int msg_decode(const uint8_t in[MSG_SIZE], Message *out) {
    out->type = in[OFF_TYPE];
    out->side = in[OFF_SIDE];
    out->flags = in[OFF_FLAGS];
    out->reason = in[OFF_REASON];
    /* 8 bytes of symbol, then our own '\0' so it is always a valid C string
     * even if the sender used all 8 characters. */
    memcpy(out->symbol, in + OFF_SYMBOL, SYMBOL_LEN);
    out->symbol[SYMBOL_LEN] = '\0';
    out->order_id = get_u64(in + OFF_ORDER_ID);
    out->price = get_u32(in + OFF_PRICE);
    out->qty = get_u32(in + OFF_QTY);
    out->aux = get_u32(in + OFF_AUX);

    if (out->type < MSG_NEW_ORDER || out->type > MSG_BOOK) {
        return -1; /* unknown message type */
    }
    return 0;
}

/* Name of a message type for printing. */
const char *msg_type_name(uint8_t type) {
    switch (type) {
    case MSG_NEW_ORDER: return "NEW_ORDER";
    case MSG_CANCEL:    return "CANCEL";
    case MSG_ACK:       return "ACK";
    case MSG_REJECT:    return "REJECT";
    case MSG_FILL:      return "FILL";
    case MSG_CANCELED:  return "CANCELED";
    case MSG_BOOK:      return "BOOK";
    default:            return "?";
    }
}
