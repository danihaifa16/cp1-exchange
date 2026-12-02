/*
 * book.c - price-time priority matching for one symbol.
 * Contract: include/exchange/book.h (official, unchanged).
 *
 * Design (the report must explain these):
 *  - Best price quickly: each side is a list SORTED best-first, so the best
 *    bid/ask is always the head: O(1).
 *  - Time order inside a price level: a new order is inserted AFTER every
 *    order with the same price, so older orders stay in front.
 *    Insertion walks the list: O(n) in the number of resting orders.
 *  - Finding an order to cancel: linear search by id: O(n). (Stretch X2
 *    would add a hash map id -> node for O(1).)
 *  - Memory: the book owns every OrderNode. It mallocs one when an order
 *    rests and frees it when the order is filled, cancelled or destroyed.
 *
 * About `OrderNode **pp` (pointer to pointer): pp points at one of the
 * links of the list: first at book->bids, then at some node's `next`.
 *   *pp                 the current node
 *   *pp = x             re-link: insert or remove at this spot
 *   pp = &(*pp)->next   step forward
 * so inserting/removing at the head or in the middle is the same code.
 */
#include "exchange/book.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

/* One resting order in a sorted singly linked list. */
typedef struct OrderNode {
    Order order;            /* order.qty = quantity still open */
    struct OrderNode *next;
} OrderNode;

/* Opaque in book.h: only this file sees the fields. */
struct OrderBook {
    OrderNode *bids; /* buy orders: highest price first, oldest first within a price */
    OrderNode *asks; /* sell orders: lowest price first, oldest first within a price */
    size_t count;    /* resting orders, both sides */
};

/* An empty book: both lists NULL. NULL if out of memory. */
OrderBook *book_create(void) {
    OrderBook *book = malloc(sizeof *book);
    if (book == NULL) {
        return NULL;
    }
    book->bids = NULL;
    book->asks = NULL;
    book->count = 0;
    return book;
}

/* Free one list node by node (save `next` before freeing). */
static void free_list(OrderNode *node) {
    while (node != NULL) {
        OrderNode *next = node->next;
        free(node);
        node = next;
    }
}

/* Free both sides, then the book. book_destroy(NULL) does nothing. */
void book_destroy(OrderBook *book) {
    if (book == NULL) {
        return;
    }
    free_list(book->bids);
    free_list(book->asks);
    free(book);
}

/* Is a resting order with this id in this list? */
static bool list_has(const OrderNode *node, OrderId id) {
    for (; node != NULL; node = node->next) {
        if (node->order.id == id) {
            return true;
        }
    }
    return false;
}

/* Does an incoming order at `price` trade with a resting order at `resting`?
 * Buyer: if the seller asks no more than the buyer pays.
 * Seller: if the buyer bids at least what the seller asks. */
static bool crosses(Side incoming, Price price, Price resting) {
    return incoming == SIDE_BUY ? price >= resting : price <= resting;
}

/* Must a new order go BEFORE the existing node priced `cur`? Only if its
 * price is strictly better. Equal price -> after (it arrived later). */
static bool goes_before(Side side, Price price, Price cur) {
    return side == SIDE_BUY ? price > cur : price < cur;
}

/* Insert a node at its price-time position. */
static void insert_sorted(OrderBook *book, OrderNode *node) {
    OrderNode **pp = (node->order.side == SIDE_BUY) ? &book->bids : &book->asks;
    while (*pp != NULL &&
           !goes_before(node->order.side, node->order.price, (*pp)->order.price)) {
        pp = &(*pp)->next;
    }
    node->next = *pp; /* the new node points at what was here */
    *pp = node;       /* and the link now points at the new node */
}

/* The main operation. */
BookStatus book_submit(OrderBook *book, const Order *order,
                       TradeCallback on_trade, void *ctx, Qty *rested) {
    if (rested != NULL) {
        *rested = 0;
    }
    /* Field checks (book.h): side B/S, qty and price above 0. */
    if (book == NULL || order == NULL || order->qty == 0 || order->price == 0 ||
        (order->side != SIDE_BUY && order->side != SIDE_SELL)) {
        return BOOK_INVALID;
    }
    if (list_has(book->bids, order->id) || list_has(book->asks, order->id)) {
        return BOOK_DUPLICATE_ID; /* ids must be unique among resting orders */
    }
    bool ioc = (order->flags & ORDER_IOC) != 0;

    /* Allocate the node BEFORE trading if the order may rest, so an
     * out-of-memory failure leaves the book unchanged. */
    OrderNode *node = NULL;
    if (!ioc) {
        node = malloc(sizeof *node);
        if (node == NULL) {
            return BOOK_NO_MEMORY;
        }
    }

    Order in = *order;  /* working copy: in.qty shrinks as it fills */
    OrderNode **opposite = (in.side == SIDE_BUY) ? &book->asks : &book->bids;

    /* Walk the other side from the best price while the prices cross. */
    while (in.qty > 0 && *opposite != NULL &&
           crosses(in.side, in.price, (*opposite)->order.price)) {
        Order *rest = &(*opposite)->order;
        Qty q = in.qty < rest->qty ? in.qty : rest->qty; /* the smaller of the two */
        in.qty -= q;
        rest->qty -= q;

        Trade t;
        t.price = rest->price; /* the RESTING order's price, never the limit */
        t.qty = q;
        t.aggressor = in.side;
        if (in.side == SIDE_BUY) {
            t.buy_id = in.id;     t.buy_owner = in.owner;
            t.sell_id = rest->id; t.sell_owner = rest->owner;
        } else {
            t.sell_id = in.id;    t.sell_owner = in.owner;
            t.buy_id = rest->id;  t.buy_owner = rest->owner;
        }
        if (rest->qty == 0) { /* fully filled resting order leaves the book */
            OrderNode *done = *opposite;
            *opposite = done->next;
            free(done);
            book->count--;
        }
        /* Report AFTER the book is consistent; the callback must not call
         * back into the book (book.h). */
        if (on_trade != NULL) {
            on_trade(&t, ctx);
        }
    }

    if (in.qty > 0 && !ioc) {
        node->order = in;  /* rest the remainder with its reduced qty */
        insert_sorted(book, node);
        book->count++;
        if (rested != NULL) {
            *rested = in.qty;
        }
    } else {
        free(node);        /* not needed; free(NULL) is allowed */
    }
    return BOOK_OK;
}

/* Unlink and free the node with this id from one list. */
static bool list_cancel(OrderNode **pp, OrderId id, Qty *cancelled) {
    for (; *pp != NULL; pp = &(*pp)->next) {
        if ((*pp)->order.id == id) {
            OrderNode *gone = *pp;
            if (cancelled != NULL) {
                *cancelled = gone->order.qty;
            }
            *pp = gone->next;
            free(gone);
            return true;
        }
    }
    return false;
}

/* Cancel by id: look in bids, then in asks. */
BookStatus book_cancel(OrderBook *book, OrderId id, Qty *cancelled) {
    if (cancelled != NULL) {
        *cancelled = 0;
    }
    if (book == NULL) {
        return BOOK_INVALID;
    }
    if (list_cancel(&book->bids, id, cancelled) || list_cancel(&book->asks, id, cancelled)) {
        book->count--;
        return BOOK_OK;
    }
    return BOOK_NOT_FOUND;
}

/* Head price of a sorted list plus the qty of every node at that price.
 * price and qty may be NULL (book.h). */
static int best_level(const OrderNode *node, Price *price, Qty *qty) {
    if (node == NULL) {
        return 0;
    }
    Price p = node->order.price;
    uint64_t total = 0; /* 64 bits: many orders at one price cannot overflow */
    for (; node != NULL && node->order.price == p; node = node->next) {
        total += node->order.qty;
    }
    if (price != NULL) {
        *price = p;
    }
    if (qty != NULL) {
        *qty = total > UINT32_MAX ? UINT32_MAX : (Qty)total;
    }
    return 1;
}

int book_best_bid(const OrderBook *book, Price *price, Qty *qty) {
    return book != NULL ? best_level(book->bids, price, qty) : 0;
}

int book_best_ask(const OrderBook *book, Price *price, Qty *qty) {
    return book != NULL ? best_level(book->asks, price, qty) : 0;
}

/* Number of resting orders, both sides together. */
size_t book_order_count(const OrderBook *book) {
    return book != NULL ? book->count : 0;
}
