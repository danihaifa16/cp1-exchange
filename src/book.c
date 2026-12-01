/*
 * book.c - price-time priority matching for one symbol.
 *
 * About `OrderNode **pp` ("pointer to pointer"), used in several functions:
 * a linked list is reached through pointers: book->bids points to the first
 * node, each node's `next` points to the following one. `pp` points to ONE
 * OF THOSE POINTERS (first book->bids, then node->next, ...). So:
 *   *pp            is the current node
 *   *pp = new      replaces the link: insert or remove at this spot
 *   pp = &(*pp)->next   moves one step forward
 * This way inserting/removing at the head and in the middle is the same code.
 */
#include "book.h"

#include <stdlib.h>
#include <string.h>

/* Copy a symbol safely: at most SYMBOL_LEN chars, always '\0'-terminated. */
static void copy_symbol(char dst[SYMBOL_LEN + 1], const char *src) {
    strncpy(dst, src, SYMBOL_LEN);
    dst[SYMBOL_LEN] = '\0';
}

/* Empty book: both lists are NULL (no nodes). */
void book_init(Book *book, const char *symbol) {
    copy_symbol(book->symbol, symbol);
    book->bids = NULL;
    book->asks = NULL;
}

/* Free one list, node by node. Save `next` before freeing the node. */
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

/* Search one list for (owner, id). */
static bool list_has(const OrderNode *node, uint32_t owner, OrderId id) {
    for (; node != NULL; node = node->next) {
        if (node->order.owner == owner && node->order.id == id) {
            return true;
        }
    }
    return false;
}

/* Is (owner, id) resting on either side? */
bool book_has_order(const Book *book, uint32_t owner, OrderId id) {
    return list_has(book->bids, owner, id) || list_has(book->asks, owner, id);
}

/* All the reasons an order can be refused, checked in a fixed order. */
RejectReason book_validate(const Book *book, const Order *order) {
    if (order->side != SIDE_BUY && order->side != SIDE_SELL) {
        return REJECT_BAD_SIDE;
    }
    if (order->qty == 0) {
        return REJECT_BAD_QTY;
    }
    if (order->price == 0) {
        return REJECT_BAD_PRICE;
    }
    if ((order->flags & ~ORDER_IOC) != 0) {
        return REJECT_BAD_FLAGS; /* some bit other than IOC is set */
    }
    if (book_has_order(book, order->owner, order->id)) {
        return REJECT_DUPLICATE_ID;
    }
    return REJECT_NONE;
}

/* Does an incoming order at `price` trade with a resting order at `resting`?
 * A buyer trades if the seller asks no more than the buyer pays;
 * a seller trades if the buyer bids at least what the seller asks. */
static bool crosses(Side incoming_side, Price price, Price resting) {
    if (incoming_side == SIDE_BUY) {
        return price >= resting;
    }
    return price <= resting;
}

/* Should the new order go BEFORE the existing node `cur` in its list?
 * Only if its price is strictly better. Equal price -> it goes after
 * (it arrived later, so it has lower time priority). */
static bool goes_before(Side side, Price price, Price cur) {
    if (side == SIDE_BUY) {
        return price > cur; /* bids: higher is better */
    }
    return price < cur;     /* asks: lower is better */
}

/* Put a node into its side at the right spot. */
static void insert_sorted(Book *book, OrderNode *node) {
    OrderNode **pp = (node->order.side == SIDE_BUY) ? &book->bids : &book->asks;
    /* Walk forward until we reach the end, or a node we should go before. */
    while (*pp != NULL &&
           !goes_before(node->order.side, node->order.price, (*pp)->order.price)) {
        pp = &(*pp)->next;
    }
    node->next = *pp; /* new node points at what was here */
    *pp = node;       /* and the link now points at the new node */
}

/* The main operation. See book.h. */
RejectReason book_submit(Book *book, const Order *order,
                         TradeCallback on_trade, void *ctx, SubmitResult *result) {
    RejectReason why = book_validate(book, order);
    if (why != REJECT_NONE) {
        return why;
    }

    /* If the order will rest, allocate its node BEFORE trading, so a malloc
     * failure can still be reported with the book unchanged. */
    bool is_ioc = (order->flags & ORDER_IOC) != 0;
    OrderNode *node = NULL;
    if (!is_ioc) {
        node = malloc(sizeof *node);
        if (node == NULL) {
            return REJECT_NO_MEMORY;
        }
    }

    Order in = *order;           /* our working copy; in.qty shrinks as we fill */
    Qty filled = 0;
    OrderNode **opposite = (in.side == SIDE_BUY) ? &book->asks : &book->bids;

    /* Match against the best resting order while the prices cross. */
    while (in.qty > 0 && *opposite != NULL &&
           crosses(in.side, in.price, (*opposite)->order.price)) {
        Order *rest = &(*opposite)->order;          /* best opposite order */
        Qty q = in.qty < rest->qty ? in.qty : rest->qty; /* min of the two */
        in.qty -= q;
        rest->qty -= q;
        filled += q;

        /* Describe the trade. Price is always the RESTING order's price. */
        Trade t;
        copy_symbol(t.symbol, book->symbol);
        t.price = rest->price;
        t.qty = q;
        t.aggressor = in.side;
        if (in.side == SIDE_BUY) {
            t.buy_id = in.id;    t.buy_owner = in.owner;    t.buy_left = in.qty;
            t.sell_id = rest->id; t.sell_owner = rest->owner; t.sell_left = rest->qty;
        } else {
            t.sell_id = in.id;   t.sell_owner = in.owner;   t.sell_left = in.qty;
            t.buy_id = rest->id;  t.buy_owner = rest->owner;  t.buy_left = rest->qty;
        }
        if (on_trade != NULL) {
            on_trade(&t, ctx);
        }

        /* A fully filled resting order leaves the book. */
        if (rest->qty == 0) {
            OrderNode *done = *opposite;
            *opposite = done->next; /* unlink the head */
            free(done);
        }
    }

    bool rested = false;
    if (in.qty > 0 && !is_ioc) {
        node->order = in;       /* rest the remainder with its reduced qty */
        insert_sorted(book, node);
        rested = true;
    } else {
        free(node);             /* fully filled, or IOC: node not needed (free(NULL) is fine) */
    }

    if (result != NULL) {
        result->filled = filled;
        result->remaining = in.qty;
        result->rested = rested;
    }
    return REJECT_NONE;
}

/* Remove (owner, id) from one list if present. */
static bool list_cancel(OrderNode **pp, uint32_t owner, OrderId id, Qty *qty) {
    for (; *pp != NULL; pp = &(*pp)->next) {
        if ((*pp)->order.owner == owner && (*pp)->order.id == id) {
            OrderNode *gone = *pp;
            if (qty != NULL) {
                *qty = gone->order.qty;
            }
            *pp = gone->next; /* unlink */
            free(gone);
            return true;
        }
    }
    return false;
}

/* Cancel one order: look in bids, then asks. */
bool book_cancel(Book *book, uint32_t owner, OrderId id, Qty *cancelled_qty) {
    return list_cancel(&book->bids, owner, id, cancelled_qty) ||
           list_cancel(&book->asks, owner, id, cancelled_qty);
}

/* Remove every node of `owner` from one list. Only advance `pp` when we
 * keep the node: after unlinking, *pp already is the next node. */
static int list_cancel_owner(OrderNode **pp, uint32_t owner) {
    int removed = 0;
    while (*pp != NULL) {
        if ((*pp)->order.owner == owner) {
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

/* Cancel everything a disconnected client left behind. */
int book_cancel_owner(Book *book, uint32_t owner) {
    return list_cancel_owner(&book->bids, owner) +
           list_cancel_owner(&book->asks, owner);
}

/* Best level of one (already sorted) list: the head's price, plus the
 * quantity of every following node at that same price. */
static bool best_level(const OrderNode *node, Price *price, Qty *qty) {
    if (node == NULL) {
        *price = 0;
        *qty = 0;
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

/* Count nodes on one side. */
int book_count(const Book *book, Side side) {
    int n = 0;
    for (const OrderNode *node = (side == SIDE_BUY) ? book->bids : book->asks;
         node != NULL; node = node->next) {
        n++;
    }
    return n;
}
