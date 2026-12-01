/*
 * book.c - price-time priority matching for one symbol.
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
#include "book.h"

#include <stdlib.h>

/* Both lists empty, self-trade prevention off. */
void book_init(Book *book) {
    book->bids = NULL;
    book->asks = NULL;
    book->self_trade_prevention = false;
}

/* Free one list node by node (save `next` before freeing). */
static void free_list(OrderNode *node) {
    while (node != NULL) {
        OrderNode *next = node->next;
        free(node);
        node = next;
    }
}

/* Free both sides. */
void book_destroy(Book *book) {
    free_list(book->bids);
    free_list(book->asks);
    book->bids = NULL;
    book->asks = NULL;
}

/* Field checks required by handout rule 3. */
RejectReason book_validate(const Order *order) {
    if (order->side != SIDE_BUY && order->side != SIDE_SELL) {
        return REJ_INVALID;
    }
    if (order->qty == 0 || order->price == 0) {
        return REJ_INVALID;
    }
    if ((order->flags & ~ORDER_IOC) != 0) {
        return REJ_INVALID; /* some bit other than IOC is set */
    }
    return REJ_NONE;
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
static void insert_sorted(Book *book, OrderNode *node) {
    OrderNode **pp = (node->order.side == SIDE_BUY) ? &book->bids : &book->asks;
    while (*pp != NULL &&
           !goes_before(node->order.side, node->order.price, (*pp)->order.price)) {
        pp = &(*pp)->next;
    }
    node->next = *pp; /* the new node points at what was here */
    *pp = node;       /* and the link now points at the new node */
}

/* The main operation. */
RejectReason book_submit(Book *book, const Order *order,
                         TradeCallback on_trade, void *ctx, SubmitResult *result) {
    RejectReason why = book_validate(order);
    if (why != REJ_NONE) {
        return why;
    }
    bool ioc = (order->flags & ORDER_IOC) != 0;

    /* Allocate the node BEFORE trading if the order may rest, so an
     * out-of-memory reject leaves the book unchanged. */
    OrderNode *node = NULL;
    if (!ioc) {
        node = malloc(sizeof *node);
        if (node == NULL) {
            return REJ_INVALID;
        }
    }

    Order in = *order;  /* working copy: in.qty shrinks as it fills */
    Qty filled = 0;
    bool self_trade = false;
    OrderNode **opposite = (in.side == SIDE_BUY) ? &book->asks : &book->bids;

    /* Walk the other side from the best price while the prices cross. */
    while (in.qty > 0 && *opposite != NULL &&
           crosses(in.side, in.price, (*opposite)->order.price)) {
        Order *rest = &(*opposite)->order;
        if (book->self_trade_prevention && rest->trader == in.trader) {
            self_trade = true; /* X6: stop; the remainder is cancelled below */
            break;
        }
        Qty q = in.qty < rest->qty ? in.qty : rest->qty; /* the smaller of the two */
        in.qty -= q;
        rest->qty -= q;
        filled += q;

        Trade t;
        t.price = rest->price; /* the RESTING order's price, never the limit */
        t.qty = q;
        t.aggressor = in.side;
        if (in.side == SIDE_BUY) {
            t.buy_id = in.id;    t.buyer = in.trader;    t.buy_left = in.qty;
            t.sell_id = rest->id; t.seller = rest->trader; t.sell_left = rest->qty;
        } else {
            t.sell_id = in.id;   t.seller = in.trader;   t.sell_left = in.qty;
            t.buy_id = rest->id;  t.buyer = rest->trader;  t.buy_left = rest->qty;
        }
        if (on_trade != NULL) {
            on_trade(&t, ctx);
        }
        if (rest->qty == 0) { /* fully filled resting order leaves the book */
            OrderNode *done = *opposite;
            *opposite = done->next;
            free(done);
        }
    }

    bool rested = false;
    if (in.qty > 0 && !ioc && !self_trade) {
        node->order = in;  /* rest the remainder with its reduced qty */
        insert_sorted(book, node);
        rested = true;
    } else {
        free(node);        /* not needed; free(NULL) is allowed */
    }

    if (result != NULL) {
        result->filled = filled;
        result->remaining = in.qty;
        result->rested = rested;
        result->self_trade = self_trade;
    }
    return REJ_NONE;
}

/* Unlink and free the node with this id from one list. */
static bool list_cancel(OrderNode **pp, OrderId id, Qty *open_qty) {
    for (; *pp != NULL; pp = &(*pp)->next) {
        if ((*pp)->order.id == id) {
            OrderNode *gone = *pp;
            if (open_qty != NULL) {
                *open_qty = gone->order.qty;
            }
            *pp = gone->next;
            free(gone);
            return true;
        }
    }
    return false;
}

/* Cancel by internal id: look in bids, then in asks. */
bool book_cancel(Book *book, OrderId id, Qty *open_qty) {
    return list_cancel(&book->bids, id, open_qty) ||
           list_cancel(&book->asks, id, open_qty);
}

/* Remove every node of one trader. Advance pp only when keeping a node:
 * after an unlink, *pp already is the next node. */
static int list_cancel_trader(OrderNode **pp, uint32_t trader) {
    int removed = 0;
    while (*pp != NULL) {
        if ((*pp)->order.trader == trader) {
            OrderNode *gone = *pp;
            *pp = gone->next;
            free(gone);
            removed++;
        } else {
            pp = &(*pp)->next;
        }
    }
    return removed;
}

/* Cancel-on-disconnect helper. */
int book_cancel_trader(Book *book, uint32_t trader) {
    return list_cancel_trader(&book->bids, trader) +
           list_cancel_trader(&book->asks, trader);
}

/* Head price of a sorted list plus the qty of every node at that price. */
static bool best_level(const OrderNode *node, Price *price, Qty *qty) {
    *price = 0;
    *qty = 0;
    if (node == NULL) {
        return false;
    }
    Price p = node->order.price;
    Qty total = 0;
    for (; node != NULL && node->order.price == p; node = node->next) {
        total += node->order.qty;
    }
    *price = p;
    *qty = total;
    return true;
}

bool book_best_bid(const Book *book, Price *price, Qty *qty) {
    return best_level(book->bids, price, qty);
}

bool book_best_ask(const Book *book, Price *price, Qty *qty) {
    return best_level(book->asks, price, qty);
}

/* Count the nodes on one side. */
int book_count(const Book *book, Side side) {
    int n = 0;
    for (const OrderNode *x = (side == SIDE_BUY) ? book->bids : book->asks; x != NULL; x = x->next) {
        n++;
    }
    return n;
}
