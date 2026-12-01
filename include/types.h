/*
 * types.h - the basic vocabulary shared by every module.
 *
 * These names (Order, Trade, Price, Side, ORDER_IOC, RejectReason) mirror
 * the names in the project handout. The official header in
 * include/exchange/ may define them slightly differently; every guess is
 * listed in ASSUMPTIONS.md so we can check it when the starter repo arrives.
 */
#ifndef CP1_TYPES_H
#define CP1_TYPES_H

#include <stdint.h>

/* A price in integer "ticks" (we assume 1 tick = 1 cent, so 10050 = 100.50).
 * Integers, never float/double: money must be exact. */
typedef uint32_t Price;

/* A quantity of shares. */
typedef uint32_t Qty;

/* An order id. Chosen by the client; unique per connection. */
typedef uint64_t OrderId;

/* Buy or sell. The numbers are what travels on the wire. */
typedef enum {
    SIDE_BUY = 0,
    SIDE_SELL = 1
} Side;

/* Order flags (a bit mask).
 * ORDER_IOC = "Immediate Or Cancel": trade what you can right now,
 * cancel whatever is left instead of resting it in the book. */
#define ORDER_IOC 0x01u

/* Why the exchange refused a request. 0 means "not rejected". */
typedef enum {
    REJECT_NONE = 0,
    REJECT_BAD_SIDE = 1,      /* side is not 0 or 1 */
    REJECT_BAD_QTY = 2,       /* quantity is 0 */
    REJECT_BAD_PRICE = 3,     /* price is 0 */
    REJECT_BAD_SYMBOL = 4,    /* empty symbol, or too many symbols */
    REJECT_DUPLICATE_ID = 5,  /* this connection already has a live order with this id */
    REJECT_UNKNOWN_ORDER = 6, /* cancel for an order that does not exist (or is not yours) */
    REJECT_BAD_TYPE = 7,      /* message type the exchange does not accept */
    REJECT_BAD_FLAGS = 8,     /* unknown flag bits set */
    REJECT_NO_MEMORY = 9      /* exchange could not store the order (malloc failed) */
} RejectReason;

/* A symbol is up to 8 ASCII characters ("AAPL"). We store one extra byte
 * for the '\0' terminator so it can be printed as a normal C string. */
#define SYMBOL_LEN 8

/* One order, as stored in the order book. */
typedef struct {
    OrderId id;                   /* client's id for this order */
    uint32_t owner;               /* which connection sent it */
    Side side;                    /* buy or sell */
    Price price;                  /* limit price */
    Qty qty;                      /* quantity still open (shrinks on fills) */
    uint8_t flags;                /* ORDER_IOC, ... */
    char symbol[SYMBOL_LEN + 1];  /* "AAPL\0" */
} Order;

/* One trade (a "fill") between a buyer and a seller. */
typedef struct {
    char symbol[SYMBOL_LEN + 1];
    Price price;          /* trade price = price of the order that was resting */
    Qty qty;              /* how many shares changed hands */
    OrderId buy_id;       /* buyer's order id ... */
    uint32_t buy_owner;   /* ... and connection */
    Qty buy_left;         /* buyer's open quantity after this trade */
    OrderId sell_id;
    uint32_t sell_owner;
    Qty sell_left;
    Side aggressor;       /* side of the incoming order that caused the trade */
} Trade;

#endif /* CP1_TYPES_H */
