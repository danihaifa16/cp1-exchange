/* Tests for book.c: the handout's worked example, price-time priority,
 * partial fills, IOC, cancel, cancel-by-trader, best bid/ask, validation,
 * self-trade prevention (X6), and a random stress run for ASan. */
#include <string.h>

#include "book.h"
#include "test.h"

/* ---- helpers --------------------------------------------------------- */

typedef struct {
    Trade t[64];
    int n;
} Recorder;

/* TradeCallback for tests: remember every trade. */
static void record(const Trade *t, void *ctx) {
    Recorder *r = ctx;
    if (r->n < 64) {
        r->t[r->n++] = *t;
    }
}

/* Build an order. */
static Order mk(OrderId id, uint32_t trader, Side side, Price price, Qty qty, uint8_t flags) {
    Order o;
    memset(&o, 0, sizeof o);
    o.id = id;
    o.trader = trader;
    o.side = side;
    o.price = price;
    o.qty = qty;
    o.flags = flags;
    return o;
}

/* Submit, recording trades; returns the reject reason. */
static RejectReason sub(Book *b, Order o, Recorder *r, SubmitResult *res) {
    return book_submit(b, &o, record, r, res);
}

enum { ANA, BEN, CRIS, DANA, EVE };

/* ---- tests ----------------------------------------------------------- */

/* Handout section 1 example: Dana BUY 180 @ 100.03 against the ACME book. */
static void test_handout_worked_example(void) {
    Book b;
    book_init(&b);
    Recorder r = {0};
    sub(&b, mk(1, EVE, SIDE_BUY, 9999, 300, 0), &r, NULL);
    sub(&b, mk(2, EVE, SIDE_BUY, 9998, 500, 0), &r, NULL);
    sub(&b, mk(3, ANA, SIDE_SELL, 10001, 100, 0), &r, NULL);  /* 09:00:01 */
    sub(&b, mk(4, BEN, SIDE_SELL, 10001, 50, 0), &r, NULL);   /* 09:00:03 */
    sub(&b, mk(5, CRIS, SIDE_SELL, 10003, 200, 0), &r, NULL); /* 09:00:04 */
    Price p;
    Qty q;
    book_best_bid(&b, &p, &q);
    CHECK_EQ(p, 9999);
    book_best_ask(&b, &p, &q);
    CHECK_EQ(p, 10001);
    CHECK_EQ(q, 150);  /* 100 Ana + 50 Ben at the best level */

    SubmitResult res;
    CHECK_EQ(sub(&b, mk(6, DANA, SIDE_BUY, 10003, 180, 0), &r, &res), REJ_NONE);
    CHECK_EQ(r.n, 3);
    CHECK_EQ(r.t[0].seller, ANA);  CHECK_EQ(r.t[0].qty, 100); CHECK_EQ(r.t[0].price, 10001);
    CHECK_EQ(r.t[1].seller, BEN);  CHECK_EQ(r.t[1].qty, 50);  CHECK_EQ(r.t[1].price, 10001);
    CHECK_EQ(r.t[2].seller, CRIS); CHECK_EQ(r.t[2].qty, 30);  CHECK_EQ(r.t[2].price, 10003);
    CHECK_EQ(r.t[2].sell_left, 170);
    CHECK_EQ(r.t[2].buy_left, 0);
    CHECK_EQ(r.t[0].aggressor, SIDE_BUY);
    CHECK_EQ(res.filled, 180);
    CHECK(!res.rested);
    book_best_ask(&b, &p, &q);
    CHECK_EQ(p, 10003);  /* new best ask ... */
    CHECK_EQ(q, 170);    /* ... with Cris's remaining 170 */
    book_best_bid(&b, &p, &q);
    CHECK_EQ(p, 9999);   /* spread is now 0.04 */
    book_destroy(&b);
}

/* Empty sides report false and zeros. */
static void test_empty_book(void) {
    Book b;
    book_init(&b);
    Price p = 1;
    Qty q = 1;
    CHECK(!book_best_bid(&b, &p, &q));
    CHECK_EQ(p, 0);
    CHECK_EQ(q, 0);
    CHECK(!book_best_ask(&b, &p, &q));
    book_destroy(&b);
}

/* Bids are sorted high to low; a sell sweeps them in that order. */
static void test_sell_sweeps_bids(void) {
    Book b;
    book_init(&b);
    Recorder r = {0};
    sub(&b, mk(1, ANA, SIDE_BUY, 98, 1, 0), &r, NULL);
    sub(&b, mk(2, ANA, SIDE_BUY, 100, 1, 0), &r, NULL);
    sub(&b, mk(3, ANA, SIDE_BUY, 99, 1, 0), &r, NULL);
    sub(&b, mk(4, BEN, SIDE_SELL, 97, 3, 0), &r, NULL);
    CHECK_EQ(r.n, 3);
    CHECK_EQ(r.t[0].price, 100);
    CHECK_EQ(r.t[1].price, 99);
    CHECK_EQ(r.t[2].price, 98);
    CHECK_EQ(r.t[2].aggressor, SIDE_SELL);
    CHECK_EQ(book_count(&b, SIDE_BUY), 0);
    CHECK_EQ(book_count(&b, SIDE_SELL), 0);
    book_destroy(&b);
}

/* An incoming order that does not cross rests with its remainder. */
static void test_partial_then_rest(void) {
    Book b;
    book_init(&b);
    Recorder r = {0};
    SubmitResult res;
    sub(&b, mk(1, ANA, SIDE_SELL, 101, 2, 0), &r, NULL);
    sub(&b, mk(2, ANA, SIDE_SELL, 103, 1, 0), &r, NULL);
    sub(&b, mk(3, BEN, SIDE_BUY, 102, 5, 0), &r, &res);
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

/* The resting order is partially filled and keeps its place. */
static void test_partial_fill_resting(void) {
    Book b;
    book_init(&b);
    Recorder r = {0};
    sub(&b, mk(1, ANA, SIDE_BUY, 100, 10, 0), &r, NULL);
    sub(&b, mk(2, BEN, SIDE_BUY, 100, 10, 0), &r, NULL);
    sub(&b, mk(3, CRIS, SIDE_SELL, 100, 4, 0), &r, NULL);
    sub(&b, mk(4, CRIS, SIDE_SELL, 100, 7, 0), &r, NULL);
    CHECK_EQ(r.n, 3);
    CHECK_EQ(r.t[0].buyer, ANA); CHECK_EQ(r.t[0].buy_left, 6);
    CHECK_EQ(r.t[1].buyer, ANA); CHECK_EQ(r.t[1].qty, 6);   /* Ana still first */
    CHECK_EQ(r.t[2].buyer, BEN); CHECK_EQ(r.t[2].qty, 1);
    book_destroy(&b);
}

/* IOC fills what it can and never rests, also when nothing fills. */
static void test_ioc(void) {
    Book b;
    book_init(&b);
    Recorder r = {0};
    SubmitResult res;
    sub(&b, mk(1, ANA, SIDE_SELL, 100, 3, 0), &r, NULL);
    CHECK_EQ(sub(&b, mk(2, BEN, SIDE_BUY, 100, 10, ORDER_IOC), &r, &res), REJ_NONE);
    CHECK_EQ(res.filled, 3);
    CHECK_EQ(res.remaining, 7);
    CHECK(!res.rested);
    CHECK_EQ(sub(&b, mk(3, BEN, SIDE_BUY, 100, 5, ORDER_IOC), &r, &res), REJ_NONE);
    CHECK_EQ(res.filled, 0);
    CHECK_EQ(res.remaining, 5);
    CHECK(!res.rested);
    CHECK_EQ(book_count(&b, SIDE_BUY), 0);
    book_destroy(&b);
}

/* Cancel by internal id, at the head and in the middle. */
static void test_cancel(void) {
    Book b;
    book_init(&b);
    Recorder r = {0};
    sub(&b, mk(1, ANA, SIDE_BUY, 100, 10, 0), &r, NULL);
    sub(&b, mk(2, ANA, SIDE_BUY, 99, 5, 0), &r, NULL);
    sub(&b, mk(3, ANA, SIDE_BUY, 98, 5, 0), &r, NULL);
    sub(&b, mk(4, BEN, SIDE_SELL, 100, 4, 0), &r, NULL);
    Qty open = 0;
    CHECK(book_cancel(&b, 2, &open)); /* middle */
    CHECK_EQ(open, 5);
    CHECK(book_cancel(&b, 1, &open)); /* head, after a partial fill */
    CHECK_EQ(open, 6);
    CHECK(!book_cancel(&b, 1, &open));
    CHECK(!book_cancel(&b, 999, NULL));
    Price p;
    Qty q;
    book_best_bid(&b, &p, &q);
    CHECK_EQ(p, 98);
    book_destroy(&b);
}

/* Cancel-on-disconnect removes one trader's orders from both sides. */
static void test_cancel_trader(void) {
    Book b;
    book_init(&b);
    Recorder r = {0};
    sub(&b, mk(1, ANA, SIDE_BUY, 100, 1, 0), &r, NULL);
    sub(&b, mk(2, BEN, SIDE_BUY, 100, 1, 0), &r, NULL);
    sub(&b, mk(3, ANA, SIDE_BUY, 99, 1, 0), &r, NULL);
    sub(&b, mk(4, ANA, SIDE_SELL, 105, 1, 0), &r, NULL);
    sub(&b, mk(5, BEN, SIDE_SELL, 106, 1, 0), &r, NULL);
    CHECK_EQ(book_cancel_trader(&b, ANA), 3);
    CHECK_EQ(book_count(&b, SIDE_BUY), 1);
    CHECK_EQ(book_count(&b, SIDE_SELL), 1);
    CHECK_EQ(book_cancel_trader(&b, ANA), 0);
    book_destroy(&b);
}

/* Rule 3 field checks: each gives REJ_INVALID and changes nothing. */
static void test_validation(void) {
    Book b;
    book_init(&b);
    Recorder r = {0};
    Order o = mk(1, ANA, SIDE_BUY, 100, 10, 0);
    o.side = (Side)0;
    CHECK_EQ(sub(&b, o, &r, NULL), REJ_INVALID);
    o.side = (Side)'b';
    CHECK_EQ(sub(&b, o, &r, NULL), REJ_INVALID);
    CHECK_EQ(sub(&b, mk(1, ANA, SIDE_BUY, 100, 0, 0), &r, NULL), REJ_INVALID);
    CHECK_EQ(sub(&b, mk(1, ANA, SIDE_BUY, 0, 10, 0), &r, NULL), REJ_INVALID);
    CHECK_EQ(sub(&b, mk(1, ANA, SIDE_BUY, 100, 10, 0x02), &r, NULL), REJ_INVALID);
    CHECK_EQ(book_count(&b, SIDE_BUY), 0);
    CHECK_EQ(sub(&b, mk(1, ANA, SIDE_BUY, 100, 10, ORDER_IOC), &r, NULL), REJ_NONE);
    book_destroy(&b);
}

/* X6: with prevention on, a trader never trades with itself; the incoming
 * remainder is cancelled. With it off (default), it does trade. */
static void test_self_trade_prevention(void) {
    Book b;
    book_init(&b);
    Recorder r = {0};
    SubmitResult res;
    sub(&b, mk(1, ANA, SIDE_SELL, 100, 5, 0), &r, NULL);
    sub(&b, mk(2, ANA, SIDE_BUY, 100, 2, 0), &r, &res);
    CHECK_EQ(r.n, 1); /* default: self-trade allowed */

    book_destroy(&b);
    book_init(&b);
    b.self_trade_prevention = true;
    r.n = 0;
    sub(&b, mk(1, BEN, SIDE_SELL, 100, 2, 0), &r, NULL);
    sub(&b, mk(2, ANA, SIDE_SELL, 100, 5, 0), &r, NULL);
    sub(&b, mk(3, ANA, SIDE_BUY, 101, 10, 0), &r, &res);
    CHECK_EQ(r.n, 1);              /* traded with Ben only */
    CHECK_EQ(r.t[0].seller, BEN);
    CHECK(res.self_trade);
    CHECK_EQ(res.remaining, 8);
    CHECK(!res.rested);            /* remainder cancelled, not rested */
    CHECK_EQ(book_count(&b, SIDE_SELL), 1); /* Ana's resting sell untouched */
    CHECK_EQ(book_count(&b, SIDE_BUY), 0);
    book_destroy(&b);
}

/* Random activity; the book must never stay crossed; ASan checks memory. */
static void test_stress(void) {
    Book b;
    book_init(&b);
    unsigned seed = 12345;
    long traded = 0;
    for (int i = 1; i <= 20000; i++) {
        seed = seed * 1103515245u + 12345u;
        Side s = (seed >> 16) & 1 ? SIDE_BUY : SIDE_SELL;
        Price p = 95 + (seed >> 8) % 11;
        Qty q = 1 + (seed >> 4) % 20;
        uint8_t f = ((seed >> 20) % 5 == 0) ? ORDER_IOC : 0;
        SubmitResult res;
        Order o = mk((OrderId)i, (uint32_t)(i % 10), s, p, q, f);
        book_submit(&b, &o, NULL, NULL, &res);
        traded += res.filled;
        if (i % 7 == 0) {
            book_cancel(&b, (OrderId)(i / 2), NULL);
        }
        Price bid, ask;
        Qty x;
        if (book_best_bid(&b, &bid, &x) && book_best_ask(&b, &ask, &x) && bid >= ask) {
            CHECK(bid < ask);
            break;
        }
    }
    CHECK(traded > 0);
    book_destroy(&b);
}

int main(void) {
    RUN(test_handout_worked_example);
    RUN(test_empty_book);
    RUN(test_sell_sweeps_bids);
    RUN(test_partial_then_rest);
    RUN(test_partial_fill_resting);
    RUN(test_ioc);
    RUN(test_cancel);
    RUN(test_cancel_trader);
    RUN(test_validation);
    RUN(test_self_trade_prevention);
    RUN(test_stress);
    return TEST_SUMMARY();
}
