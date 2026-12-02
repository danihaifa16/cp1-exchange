/*
 * types.h - the basic vocabulary shared by every module.
 *
 * Names follow the handout (Order, Trade, Price, Side, ORDER_IOC,
 * RejectReason). The official include/exchange/types.h is the contract;
 * when it arrives, replace this file with it and adapt (see ASSUMPTIONS.md).
 */
#ifndef CP1_TYPES_H
#define CP1_TYPES_H

#include <stdint.h>

/* Price in integer ticks: 1 tick = 1 cent, so $100.01 is 10001.
 * Never a double: 0.1 + 0.2 != 0.3 in binary floating point. */
typedef uint32_t Price;

/* Quantity of shares (unsigned 32-bit on the wire). */
typedef uint32_t Qty;

/* The exchange's own internal id for an order. Bots never see it. */
typedef uint64_t OrderId;

/* The id a bot chooses for its order (the wire `id` field). */
typedef uint32_t ClientOrderId;

/* Buy or sell. The values are the ASCII letters sent on the wire. */
typedef enum {
    SIDE_BUY = 'B',
    SIDE_SELL = 'S'
} Side;

/* NEW_ORDER flag bit: Immediate-Or-Cancel. Fill what you can now,
 * cancel the rest; never rest in the book. */
#define ORDER_IOC 0x01u

/* Why the exchange refused a request (sent in the REJECT `flags` byte).
 * Names are from the handout; the NUMBERS are our guess. */
typedef enum {
    REJ_NONE = 0,
    REJ_INVALID = 1,        /* bad field, bad LOGIN, unknown message type */
    REJ_NOT_LOGGED_IN = 2,  /* order or cancel before LOGIN */
    /* Numbers as in the official include/exchange/protocol.h: the course
     * exchange sends these values in REJECT's flags byte. */
    REJ_UNKNOWN_SYMBOL = 3, /* symbol not listed by the exchange */
    REJ_DUPLICATE_ID = 4,   /* client id already used by a live order of this trader */
    REJ_NOT_FOUND = 5,      /* cancel for an order that is not live */
    REJ_RISK_LIMIT = 6,     /* order qty or position limit (S3) */
    REJ_PRICE_BAND = 7      /* price > 10 % from the reference (S3) */
} RejectReason;

/* Symbols and trader names: up to 8 ASCII characters. We keep one more
 * byte for '\0' so they can be used as normal C strings. */
#define SYMBOL_LEN 8
#define NAME_LEN 8

/* One order as stored in a book (one book = one symbol). */
typedef struct {
    OrderId id;      /* exchange-internal id */
    uint32_t trader; /* index of the trader's account */
    Side side;
    Price price;     /* limit price */
    Qty qty;         /* quantity still open (shrinks on fills) */
    uint8_t flags;   /* ORDER_IOC */
} Order;

/* One trade between a buyer and a seller, reported by the book. */
typedef struct {
    Price price;        /* always the resting (maker) order's price */
    Qty qty;
    OrderId buy_id;     /* internal ids of both orders */
    OrderId sell_id;
    uint32_t buyer;     /* trader indexes */
    uint32_t seller;
    Qty buy_left;       /* open quantity of each order after this trade */
    Qty sell_left;
    Side aggressor;     /* side of the incoming (taker) order */
} Trade;

#endif /* CP1_TYPES_H */
