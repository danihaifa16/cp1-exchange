/* protocol.h — the wire protocol. Every message is exactly MSG_SIZE bytes.
 *
 * CONTRACT: do not change this file. Every group implements the SAME
 * protocol, so any group's bot can trade on any group's exchange.
 * The full byte layout is in README.md, section 5.
 *
 * Never send() a struct directly: padding and byte order differ between
 * compilers and machines (Session 8). Encode field by field, big-endian.
 */
#ifndef EXCHANGE_PROTOCOL_H
#define EXCHANGE_PROTOCOL_H

#include <stdint.h>

#include "exchange/types.h"

#define MSG_SIZE 32

typedef enum {
    /* client -> exchange, TCP */
    MSG_LOGIN     = 'L',
    MSG_NEW_ORDER = 'N',
    MSG_CANCEL    = 'C',
    /* exchange -> client, TCP */
    MSG_ACK       = 'A',
    MSG_REJECT    = 'R',
    MSG_FILL      = 'F',
    MSG_CANCELLED = 'X',
    /* market data, UDP */
    MSG_SUBSCRIBE = 'S', /* client -> exchange */
    MSG_TRADE     = 'T', /* exchange -> subscribers */
    MSG_QUOTE     = 'Q'  /* exchange -> subscribers */
} MsgType;

typedef enum {
    REJ_NONE = 0,
    REJ_INVALID,        /* malformed: qty 0, price 0, bad side... */
    REJ_NOT_LOGGED_IN,  /* order before LOGIN */
    REJ_UNKNOWN_SYMBOL,
    REJ_DUPLICATE_ID,   /* client order id already live for this trader */
    REJ_NOT_FOUND,      /* cancel for an order that is not live */
    REJ_RISK_LIMIT,     /* too big, or would exceed a position limit */
    REJ_PRICE_BAND      /* too far from the last trade price */
} RejectReason;

/* In-memory form of every message. Unused fields are 0.
 * What each field means for each type is in README.md, section 5. */
typedef struct {
    MsgType  type;
    char     side;                   /* SIDE_BUY / SIDE_SELL, or 0 */
    uint8_t  flags;                  /* NEW_ORDER: ORDER_* bits; REJECT: RejectReason */
    uint32_t id;                     /* client order id, or market-data sequence number */
    char     symbol[SYMBOL_LEN + 1]; /* always NUL-terminated in memory */
    uint32_t qty, price;
    uint32_t qty2, price2;
} Message;

/* Encode m into exactly MSG_SIZE bytes. Every byte not used by a field is 0.
 * Returns 0, or -1 if m->type is not a MsgType above or the symbol is
 * longer than SYMBOL_LEN. */
int msg_encode(const Message *m, uint8_t out[MSG_SIZE]);

/* Decode MSG_SIZE bytes into *m (symbol NUL-terminated even if all 8 wire
 * bytes are used). Returns 0, or -1 if the type byte is unknown. */
int msg_decode(const uint8_t in[MSG_SIZE], Message *m);

#endif /* EXCHANGE_PROTOCOL_H */
