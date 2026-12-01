/*
 * book.h - the order book for ONE symbol, with price-time priority.
 *
 * Not thread-safe on purpose: only the engine thread ever touches a book.
 */
#ifndef CP1_BOOK_H
#define CP1_BOOK_H

#include <stdbool.h>
#include "types.h"

/* One resting order in a linked list. */
typedef struct OrderNode {
    Order order;
    struct OrderNode *next;
} OrderNode;

typedef struct {
    char symbol[SYMBOL_LEN + 1];
    OrderNode *bids; /* buy orders: highest price first, then oldest first */
    OrderNode *asks; /* sell orders: lowest price first, then oldest first */
} Book;

/* Called once per trade, while book_submit is running.
 * `ctx` is whatever pointer you passed to book_submit. */
typedef void (*TradeCallback)(const Trade *trade, void *ctx);

/* What happened to a submitted order. */
typedef struct {
    Qty filled;    /* total quantity traded immediately */
    Qty remaining; /* quantity NOT traded (resting, or cancelled if IOC) */
    bool rested;   /* true if `remaining` now sits in the book */
} SubmitResult;

/* Start an empty book for `symbol`. */
void book_init(Book *book, const char *symbol);

/* Free every resting order. */
void book_destroy(Book *book);

/* Check an order without changing the book. REJECT_NONE if acceptable. */
RejectReason book_validate(const Book *book, const Order *order);

/* Validate, match against the other side, then rest or (IOC) cancel the remainder.
 * Calls on_trade (may be NULL) for every trade. Fills *result (may be NULL).
 * Returns REJECT_NONE on success; on any other value the book is unchanged. */
RejectReason book_submit(Book *book, const Order *order,
                         TradeCallback on_trade, void *ctx, SubmitResult *result);

/* Cancel resting order `id` of `owner`. Returns true if found;
 * *cancelled_qty (may be NULL) gets the quantity that was still open. */
bool book_cancel(Book *book, uint32_t owner, OrderId id, Qty *cancelled_qty);

/* Cancel every resting order of `owner` (used when a client disconnects).
 * Returns how many orders were removed. */
int book_cancel_owner(Book *book, uint32_t owner);

/* True if `owner` has a resting order with this id. */
bool book_has_order(const Book *book, uint32_t owner, OrderId id);

/* Best bid / best ask: price of the best level and total quantity at it.
 * Return false (and set both to 0) if that side is empty. */
bool book_best_bid(const Book *book, Price *price, Qty *qty);
bool book_best_ask(const Book *book, Price *price, Qty *qty);

/* Number of resting orders on one side (for tests and statistics). */
int book_count(const Book *book, Side side);

#endif /* CP1_BOOK_H */
