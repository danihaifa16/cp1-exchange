/* Tests for book.c: resting, crossing, price-time priority, partial fills,
 * IOC, cancel, cancel-by-owner, best bid/ask, validation. */
#include <string.h>

#include "book.h"
#include "test.h"

/* ---- helpers --------------------------------------------------------- */

/* Trades recorded by the test callback. */
typedef struct {
    Trade t[64];
    int n;
} Recorder;

/* The TradeCallback used in tests: append the trade to the Recorder. */
static void record(const Trade *t, void *ctx) {
    Recorder *r = ctx;
    if (r->n < 64) {
        r->t[r->n++] = *t;
    }
}

/* Build an order quickly. */
static Order mk(uint32_t owner, OrderId id, Side side, Price price, Qty qty, uint8_t flags) {
    Order o;
    memset(&o, 0, sizeof o);
    o.owner = owner;
    o.id = id;
    o.side = side;
    o.price = price;
    o.qty = qty;
    o.flags = flags;
    strcpy(o.symbol, "AAPL");
    return o;
}

/* Submit and return the reject reason; trades go to `r`, result to `res`. */
static RejectReason sub(Book *b, Order o, Recorder *r, SubmitResult *res) {
    return book_submit(b, &o, record, r, res);
}

/* ---- tests ----------------------------------------------------------- */

/* Non-crossing orders just rest; best bid/ask report them. */
static void test_rest_no_cross(void) {
    Book b;
    book_init(&b, "AAPL");
    Recorder r = {0};
    SubmitResult res;
    CHECK_EQ(sub(&b, mk(1, 1, SIDE_BUY, 100, 10, 0), &r, &res), REJECT_NONE);
    CHECK(res.rested);
    CHECK_EQ(res.filled, 0);
    CHECK_EQ(sub(&b, mk(2, 1, SIDE_SELL, 101, 5, 0), &r, &res), REJECT_NONE);
    CHECK_EQ(r.n, 0);
    Price p;
    Qty q;
    CHECK(book_best_bid(&b, &p, &q));
    CHECK_EQ(p, 100);
    CHECK_EQ(q, 10);
    CHECK(book_best_ask(&b, &p, &q));
    CHECK_EQ(p, 101);
    CHECK_EQ(q, 5);
    book_destroy(&b);
}

/* Empty book: best bid/ask return false and zeros. */
static void test_empty_book(void) {
    Book b;
    book_init(&b, "AAPL");
    Price p = 1;
    Qty q = 1;
    CHECK(!book_best_bid(&b, &p, &q));
    CHECK_EQ(p, 0);
    CHECK_EQ(q, 0);
    CHECK(!book_best_ask(&b, &p, &q));
    book_destroy(&b);
}

/* A crossing buy trades at the RESTING (ask) price, not its own. */
static void test_trade_at_resting_price(void) {
    Book b;
    book_init(&b, "AAPL");
    Recorder r = {0};
    SubmitResult res;
    sub(&b, mk(1, 10, SIDE_SELL, 100, 5, 0), &r, &res);
    sub(&b, mk(2, 20, SIDE_BUY, 105, 5, 0), &r, &res);
    CHECK_EQ(r.n, 1);
    CHECK_EQ(r.t[0].price, 100);
    CHECK_EQ(r.t[0].qty, 5);
    CHECK_EQ(r.t[0].buy_owner, 2);
    CHECK_EQ(r.t[0].buy_id, 20);
    CHECK_EQ(r.t[0].sell_owner, 1);
    CHECK_EQ(r.t[0].sell_id, 10);
    CHECK_EQ(r.t[0].aggressor, SIDE_BUY);
    CHECK(strcmp(r.t[0].symbol, "AAPL") == 0);
    CHECK_EQ(res.filled, 5);
    CHECK(!res.rested);
    CHECK_EQ(book_count(&b, SIDE_BUY), 0);
    CHECK_EQ(book_count(&b, SIDE_SELL), 0);
    book_destroy(&b);
}

/* Same price: the older order trades first (time priority). */
static void test_time_priority(void) {
    Book b;
    book_init(&b, "AAPL");
    Recorder r = {0};
    sub(&b, mk(1, 1, SIDE_SELL, 100, 3, 0), &r, NULL); /* first */
    sub(&b, mk(2, 2, SIDE_SELL, 100, 3, 0), &r, NULL); /* second */
    sub(&b, mk(3, 3, SIDE_BUY, 100, 4, 0), &r, NULL);
    CHECK_EQ(r.n, 2);
    CHECK_EQ(r.t[0].sell_owner, 1);
    CHECK_EQ(r.t[0].qty, 3);
    CHECK_EQ(r.t[1].sell_owner, 2);
    CHECK_EQ(r.t[1].qty, 1);
    CHECK_EQ(r.t[1].sell_left, 2); /* owner 2 still has 2 open */
    Price p;
    Qty q;
    book_best_ask(&b, &p, &q);
    CHECK_EQ(q, 2);
    book_destroy(&b);
}

/* Better price beats earlier time; a sweep walks the levels in price order. */
static void test_price_priority_and_sweep(void) {
    Book b;
    book_init(&b, "AAPL");
    Recorder r = {0};
    SubmitResult res;
    sub(&b, mk(1, 1, SIDE_SELL, 103, 1, 0), &r, NULL);
    sub(&b, mk(1, 2, SIDE_SELL, 101, 1, 0), &r, NULL);
    sub(&b, mk(1, 3, SIDE_SELL, 102, 1, 0), &r, NULL);
    sub(&b, mk(2, 9, SIDE_BUY, 102, 5, 0), &r, &res); /* takes 101, 102; not 103 */
    CHECK_EQ(r.n, 2);
    CHECK_EQ(r.t[0].price, 101);
    CHECK_EQ(r.t[1].price, 102);
    CHECK_EQ(res.filled, 2);
    CHECK_EQ(res.remaining, 3);
    CHECK(res.rested);
    Price p;
    Qty q;
    book_best_bid(&b, &p, &q);
    CHECK_EQ(p, 102);
    CHECK_EQ(q, 3);
    book_best_ask(&b, &p, &q);
    CHECK_EQ(p, 103);
    book_destroy(&b);
}

/* Bids are sorted high to low, and sells sweep them in that order. */
static void test_sell_sweeps_bids(void) {
    Book b;
    book_init(&b, "AAPL");
    Recorder r = {0};
    sub(&b, mk(1, 1, SIDE_BUY, 98, 1, 0), &r, NULL);
    sub(&b, mk(1, 2, SIDE_BUY, 100, 1, 0), &r, NULL);
    sub(&b, mk(1, 3, SIDE_BUY, 99, 1, 0), &r, NULL);
    sub(&b, mk(2, 1, SIDE_SELL, 97, 3, 0), &r, NULL);
    CHECK_EQ(r.n, 3);
    CHECK_EQ(r.t[0].price, 100);
    CHECK_EQ(r.t[1].price, 99);
    CHECK_EQ(r.t[2].price, 98);
    CHECK_EQ(r.t[2].aggressor, SIDE_SELL);
    CHECK_EQ(book_count(&b, SIDE_BUY), 0);
    CHECK_EQ(book_count(&b, SIDE_SELL), 0);
    book_destroy(&b);
}

/* Partial fill of the resting order: it stays with the reduced quantity. */
static void test_partial_fill_resting(void) {
    Book b;
    book_init(&b, "AAPL");
    Recorder r = {0};
    sub(&b, mk(1, 1, SIDE_BUY, 100, 10, 0), &r, NULL);
    sub(&b, mk(2, 1, SIDE_SELL, 100, 4, 0), &r, NULL);
    CHECK_EQ(r.n, 1);
    CHECK_EQ(r.t[0].buy_left, 6);
    CHECK_EQ(r.t[0].sell_left, 0);
    Price p;
    Qty q;
    book_best_bid(&b, &p, &q);
    CHECK_EQ(q, 6);
    CHECK_EQ(book_count(&b, SIDE_BUY), 1);
    book_destroy(&b);
}

/* IOC: trade what is available, cancel the rest, never rest. */
static void test_ioc(void) {
    Book b;
    book_init(&b, "AAPL");
    Recorder r = {0};
    SubmitResult res;
    sub(&b, mk(1, 1, SIDE_SELL, 100, 3, 0), &r, NULL);
    CHECK_EQ(sub(&b, mk(2, 1, SIDE_BUY, 100, 10, ORDER_IOC), &r, &res), REJECT_NONE);
    CHECK_EQ(res.filled, 3);
    CHECK_EQ(res.remaining, 7);
    CHECK(!res.rested);
    CHECK_EQ(book_count(&b, SIDE_BUY), 0);
    /* IOC that cannot trade at all: nothing happens. */
    sub(&b, mk(2, 2, SIDE_BUY, 100, 5, ORDER_IOC), &r, &res);
    CHECK_EQ(res.filled, 0);
    CHECK_EQ(res.remaining, 5);
    CHECK(!res.rested);
    CHECK_EQ(r.n, 1);
    book_destroy(&b);
}

/* Cancel removes the order and reports its open quantity. */
static void test_cancel(void) {
    Book b;
    book_init(&b, "AAPL");
    Recorder r = {0};
    sub(&b, mk(1, 1, SIDE_BUY, 100, 10, 0), &r, NULL);
    sub(&b, mk(1, 2, SIDE_BUY, 99, 5, 0), &r, NULL);
    sub(&b, mk(2, 1, SIDE_SELL, 100, 4, 0), &r, NULL); /* order 1 now has 6 */
    Qty left = 0;
    CHECK(!book_cancel(&b, 2, 1, &left));  /* wrong owner: not found */
    CHECK(book_cancel(&b, 1, 1, &left));
    CHECK_EQ(left, 6);
    CHECK(!book_cancel(&b, 1, 1, &left)); /* second cancel: already gone */
    Price p;
    Qty q;
    book_best_bid(&b, &p, &q);
    CHECK_EQ(p, 99);                      /* the next level is now best */
    CHECK(book_cancel(&b, 1, 2, NULL));
    CHECK_EQ(book_count(&b, SIDE_BUY), 0);
    book_destroy(&b);
}

/* Cancel-on-disconnect: every order of one owner, both sides, any position. */
static void test_cancel_owner(void) {
    Book b;
    book_init(&b, "AAPL");
    Recorder r = {0};
    sub(&b, mk(7, 1, SIDE_BUY, 100, 1, 0), &r, NULL);
    sub(&b, mk(8, 1, SIDE_BUY, 100, 1, 0), &r, NULL);
    sub(&b, mk(7, 2, SIDE_BUY, 99, 1, 0), &r, NULL);
    sub(&b, mk(7, 3, SIDE_SELL, 105, 1, 0), &r, NULL);
    sub(&b, mk(8, 2, SIDE_SELL, 106, 1, 0), &r, NULL);
    CHECK_EQ(book_cancel_owner(&b, 7), 3);
    CHECK_EQ(book_count(&b, SIDE_BUY), 1);
    CHECK_EQ(book_count(&b, SIDE_SELL), 1);
    CHECK(book_has_order(&b, 8, 1));
    CHECK(book_has_order(&b, 8, 2));
    CHECK(!book_has_order(&b, 7, 1));
    CHECK_EQ(book_cancel_owner(&b, 7), 0);
    book_destroy(&b);
}

/* Validation: each bad field gives its own reason, and nothing changes. */
static void test_validation(void) {
    Book b;
    book_init(&b, "AAPL");
    Recorder r = {0};
    Order o = mk(1, 1, SIDE_BUY, 100, 10, 0);
    o.side = 5;
    CHECK_EQ(sub(&b, o, &r, NULL), REJECT_BAD_SIDE);
    CHECK_EQ(sub(&b, mk(1, 1, SIDE_BUY, 100, 0, 0), &r, NULL), REJECT_BAD_QTY);
    CHECK_EQ(sub(&b, mk(1, 1, SIDE_BUY, 0, 10, 0), &r, NULL), REJECT_BAD_PRICE);
    CHECK_EQ(sub(&b, mk(1, 1, SIDE_BUY, 100, 10, 0x80), &r, NULL), REJECT_BAD_FLAGS);
    CHECK_EQ(book_count(&b, SIDE_BUY), 0);
    CHECK_EQ(sub(&b, mk(1, 1, SIDE_BUY, 100, 10, 0), &r, NULL), REJECT_NONE);
    CHECK_EQ(sub(&b, mk(1, 1, SIDE_SELL, 200, 1, 0), &r, NULL), REJECT_DUPLICATE_ID);
    CHECK_EQ(sub(&b, mk(2, 1, SIDE_SELL, 200, 1, 0), &r, NULL), REJECT_NONE); /* other owner may reuse id */
    CHECK_EQ(r.n, 0);
    book_destroy(&b);
}

/* Best level sums every order at the top price, not just the first one. */
static void test_best_level_sums(void) {
    Book b;
    book_init(&b, "AAPL");
    Recorder r = {0};
    sub(&b, mk(1, 1, SIDE_SELL, 50, 2, 0), &r, NULL);
    sub(&b, mk(2, 1, SIDE_SELL, 50, 3, 0), &r, NULL);
    sub(&b, mk(3, 1, SIDE_SELL, 51, 100, 0), &r, NULL);
    Price p;
    Qty q;
    book_best_ask(&b, &p, &q);
    CHECK_EQ(p, 50);
    CHECK_EQ(q, 5);
    book_destroy(&b);
}

/* Lots of random activity, then destroy: ASan/leaks check the memory. */
static void test_stress_memory(void) {
    Book b;
    book_init(&b, "AAPL");
    unsigned seed = 12345;
    long total_traded = 0;
    for (int i = 0; i < 20000; i++) {
        seed = seed * 1103515245u + 12345u;            /* simple random numbers */
        Side s = (seed >> 16) & 1 ? SIDE_BUY : SIDE_SELL;
        Price p = 95 + (seed >> 8) % 11;               /* 95..105 */
        Qty q = 1 + (seed >> 4) % 20;
        uint8_t f = ((seed >> 20) % 5 == 0) ? ORDER_IOC : 0;
        SubmitResult res;
        Order o = mk(i % 10, (OrderId)i, s, p, q, f);
        book_submit(&b, &o, NULL, NULL, &res);
        total_traded += res.filled;
        if (i % 7 == 0) {
            book_cancel(&b, (i / 2) % 10, (OrderId)(i / 2), NULL);
        }
    }
    /* The book must never be crossed: best bid < best ask. */
    Price bid, ask;
    Qty q;
    if (book_best_bid(&b, &bid, &q) && book_best_ask(&b, &ask, &q)) {
        CHECK(bid < ask);
    }
    CHECK(total_traded > 0);
    book_destroy(&b);
}

int main(void) {
    RUN(test_rest_no_cross);
    RUN(test_empty_book);
    RUN(test_trade_at_resting_price);
    RUN(test_time_priority);
    RUN(test_price_priority_and_sweep);
    RUN(test_sell_sweeps_bids);
    RUN(test_partial_fill_resting);
    RUN(test_ioc);
    RUN(test_cancel);
    RUN(test_cancel_owner);
    RUN(test_validation);
    RUN(test_best_level_sums);
    RUN(test_stress_memory);
    return TEST_SUMMARY();
}
