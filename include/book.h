/*
 * book.h - the order book for ONE symbol, with price-time priority.
 *
 * Not thread-safe, and it does not need to be: only the engine thread
 * ever touches a book (the single-writer rule).
 */
#ifndef CP1_BOOK_H
#define CP1_BOOK_H

#include <stdbool.h>
#include "types.h"

/* One resting order in a sorted singly linked list. */
typedef struct OrderNode {
    Order order;
    struct OrderNode *next;
} OrderNode;

typedef struct {
    OrderNode *bids; /* buy orders: highest price first, oldest first within a price */
    OrderNode *asks; /* sell orders: lowest price first, oldest first within a price */
    /* X6 self-trade prevention: if true, an incoming order that would
     * trade with a resting order of the SAME trader stops matching and
     * its remainder is cancelled ("cancel newest"). Off by default. */
    bool self_trade_prevention;
} Book;

/* Called once per trade while book_submit runs; `ctx` is passed through. */
typedef void (*TradeCallback)(const Trade *trade, void *ctx);

/* What happened to a submitted order. */
typedef struct {
    Qty filled;      /* traded immediately */
    Qty remaining;   /* not traded: resting, or cancelled (IOC / self-trade) */
    bool rested;     /* remaining now sits in the book */
    bool self_trade; /* matching stopped because of self-trade prevention */
} SubmitResult;

/* Empty book. */
void book_init(Book *book);

/* Free every resting order. */
void book_destroy(Book *book);

/* REJ_INVALID if side is not 'B'/'S', qty or price is 0, or a flag other
 * than ORDER_IOC is set; REJ_NONE otherwise. */
RejectReason book_validate(const Order *order);

/* Validate, match against the other side (at the resting prices), then rest
 * the remainder, or drop it if IOC. on_trade may be NULL, result may be NULL.
 * Returns REJ_NONE, REJ_INVALID, or REJ_INVALID for out-of-memory too
 * (the book is unchanged on any reject). */
RejectReason book_submit(Book *book, const Order *order,
                         TradeCallback on_trade, void *ctx, SubmitResult *result);

/* Cancel the resting order with internal id `id`. Returns true if found;
 * *open_qty (may be NULL) gets the quantity that was still open. */
bool book_cancel(Book *book, OrderId id, Qty *open_qty);

/* Cancel every resting order of `trader`. Returns how many were removed. */
int book_cancel_trader(Book *book, uint32_t trader);

/* Best bid / ask price and the TOTAL quantity at that price level.
 * Return false and set both to 0 if that side is empty. */
bool book_best_bid(const Book *book, Price *price, Qty *qty);
bool book_best_ask(const Book *book, Price *price, Qty *qty);

/* Number of resting orders on one side. */
int book_count(const Book *book, Side side);

#endif /* CP1_BOOK_H */
