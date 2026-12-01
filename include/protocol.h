/*
 * protocol.h - the 32-byte wire protocol (handout section 5).
 *
 * Every message, both directions, TCP and UDP, is exactly 32 bytes.
 * Integers are unsigned 32-bit, big-endian. Unused fields are 0.
 *
 *   offset size field
 *        0    1 type      one ASCII letter (MsgType)
 *        1    1 side      'B', 'S' or 0
 *        2    1 flags     NEW_ORDER: ORDER_IOC bits; REJECT: the RejectReason
 *        3    1 reserved  always 0
 *        4    4 id        client order id, or market-data sequence number
 *        8    8 symbol    ASCII, zero-padded; all 8 bytes if 8 chars long
 *       16    4 qty
 *       20    4 price     ticks
 *       24    4 qty2
 *       28    4 price2    ticks
 */
#ifndef CP1_PROTOCOL_H
#define CP1_PROTOCOL_H

#include <stdint.h>
#include "types.h"

#define MSG_SIZE 32

#define OFF_TYPE     0
#define OFF_SIDE     1
#define OFF_FLAGS    2
#define OFF_RESERVED 3
#define OFF_ID       4
#define OFF_SYMBOL   8
#define OFF_QTY      16
#define OFF_PRICE    20
#define OFF_QTY2     24
#define OFF_PRICE2   28

/* Message types: the ASCII letter is the value on the wire. */
typedef enum {
    MSG_LOGIN = 'L',     /* bot -> exchange TCP: symbol = trader name */
    MSG_NEW_ORDER = 'N', /* bot -> exchange TCP */
    MSG_CANCEL = 'C',    /* bot -> exchange TCP: id */
    MSG_ACK = 'A',       /* exchange -> bot TCP */
    MSG_REJECT = 'R',    /* exchange -> bot TCP: flags = reason */
    MSG_FILL = 'F',      /* exchange -> bot TCP: qty filled now, qty2 still open */
    MSG_CANCELLED = 'X', /* exchange -> bot TCP: qty cancelled */
    MSG_SUBSCRIBE = 'S', /* bot -> exchange UDP */
    MSG_TRADE = 'T',     /* exchange -> subscribers UDP: id = seq, side = aggressor */
    MSG_QUOTE = 'Q'      /* exchange -> subscribers UDP: qty/price bid, qty2/price2 ask */
} MsgType;

/* A decoded message: the wire fields as normal C values. */
typedef struct {
    uint8_t type;
    uint8_t side;
    uint8_t flags;
    uint8_t reserved;
    uint32_t id;
    char symbol[SYMBOL_LEN + 1]; /* always '\0'-terminated after decode */
    uint32_t qty;
    uint32_t price;
    uint32_t qty2;
    uint32_t price2;
} Message;

/* Big-endian helpers: most significant byte first. */
void put_u32(uint8_t *p, uint32_t value);
uint32_t get_u32(const uint8_t *p);

/* Message -> exactly MSG_SIZE bytes. The reserved byte is always sent as 0. */
void msg_encode(const Message *msg, uint8_t out[MSG_SIZE]);

/* MSG_SIZE bytes -> Message. Returns 0 if the type letter is known,
 * -1 if not (the fields are still filled in). */
int msg_decode(const uint8_t in[MSG_SIZE], Message *out);

/* True if `type` is one of the MsgType letters. */
int msg_type_known(uint8_t type);

/* Name for logs: "NEW_ORDER", ..., "?" if unknown. */
const char *msg_type_name(uint8_t type);

#endif /* CP1_PROTOCOL_H */
