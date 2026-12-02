/* types.h — the vocabulary every part of the system shares.
 *
 * CONTRACT: do not change this file. The instructor's tests, and every other
 * group's bot, assume exactly these definitions.
 */
#ifndef EXCHANGE_TYPES_H
#define EXCHANGE_TYPES_H

#include <stdint.h>

/* Money is NEVER a double: 0.1 + 0.2 != 0.3 in binary floating point.
 * Prices are integer TICKS, 1 tick = 1 cent, so $150.25 is stored as 15025. */
typedef uint32_t Price;
typedef uint32_t Qty;
typedef uint32_t OrderId;

#define PRICE_SCALE 100
#define SYMBOL_LEN  8   /* "ACME", "IBEX35"... at most 8 characters */

typedef enum { SIDE_BUY = 'B', SIDE_SELL = 'S' } Side;

/* Order flags — a bit field (Session 12). */
#define ORDER_IOC 0x01u /* immediate-or-cancel: fill what you can now, never rest */

typedef struct {
    OrderId id;    /* exchange-assigned, unique within a book */
    int     owner; /* trader id; the book only copies it into trades */
    Side    side;
    Price   price; /* limit price in ticks, > 0 */
    Qty     qty;   /* remaining quantity, > 0 */
    uint8_t flags; /* ORDER_* bits */
} Order;

typedef struct {
    OrderId buy_id, sell_id;
    int     buy_owner, sell_owner;
    Price   price;     /* always the RESTING order's price */
    Qty     qty;
    Side    aggressor; /* side of the incoming order that caused the trade */
} Trade;

#endif /* EXCHANGE_TYPES_H */
