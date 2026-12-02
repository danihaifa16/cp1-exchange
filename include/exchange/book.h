/* book.h — a limit order book for ONE symbol, with price-time priority.
 *
 * CONTRACT: do not change this file. How you implement `struct OrderBook`
 * is up to you — that is the point. The instructor's hidden tests use only
 * the functions below.
 *
 * The book is NOT thread-safe, and does not need to be: in the exchange,
 * only the engine thread ever touches a book.
 */
#ifndef EXCHANGE_BOOK_H
#define EXCHANGE_BOOK_H

#include <stddef.h>

#include "exchange/types.h"

typedef struct OrderBook OrderBook; /* opaque: defined in src/book.c */

typedef enum {
    BOOK_OK = 0,
    BOOK_INVALID,      /* NULL book/order, qty 0, price 0, or side not B/S */
    BOOK_DUPLICATE_ID, /* an order with this id is already resting */
    BOOK_NOT_FOUND,    /* cancel: no resting order with this id */
    BOOK_NO_MEMORY     /* allocation failed; trades already reported stand */
} BookStatus;

/* Called once per trade, in the order the trades happen.
 * The callback must not call back into the book. */
typedef void (*TradeCallback)(const Trade *trade, void *ctx);

/* NULL if out of memory. */
OrderBook *book_create(void);

/* Frees everything. book_destroy(NULL) does nothing. */
void book_destroy(OrderBook *book);

/* Match an incoming limit order, then rest whatever is left.
 *
 *   - A BUY matches resting SELLs priced <= its limit, lowest price first.
 *     A SELL matches resting BUYs priced >= its limit, highest price first.
 *   - At the same price, the order that arrived first fills first (FIFO).
 *   - Every trade happens at the RESTING order's price.
 *   - Whatever is left rests in the book, unless the order has ORDER_IOC.
 *
 * on_trade may be NULL. If rested is not NULL, *rested receives the
 * quantity that was added to the book (0 if fully filled, or IOC). */
BookStatus book_submit(OrderBook *book, const Order *order,
                       TradeCallback on_trade, void *ctx, Qty *rested);

/* Remove a resting order. If cancelled is not NULL, *cancelled receives
 * the quantity that was still open. */
BookStatus book_cancel(OrderBook *book, OrderId id, Qty *cancelled);

/* Best (highest) bid / best (lowest) ask. Return 1 and fill price and qty
 * (the TOTAL quantity resting at that price) if that side has orders;
 * return 0 if it is empty. price and qty may be NULL. */
int book_best_bid(const OrderBook *book, Price *price, Qty *qty);
int book_best_ask(const OrderBook *book, Price *price, Qty *qty);

/* Number of orders currently resting, both sides together. */
size_t book_order_count(const OrderBook *book);

#endif /* EXCHANGE_BOOK_H */
