/* test_book.c — public tests for the order book.
 * The instructor's hidden tests are more of the same: pass these first. */
#include "cp1_test.h"
#include "exchange/book.h"

#include <string.h>

#define MAX_TRADES 64

typedef struct {
    Trade  t[MAX_TRADES];
    size_t n;
} TradeLog;

static void record(const Trade *t, void *ctx)
{
    TradeLog *log = ctx;
    if (log->n < MAX_TRADES) log->t[log->n] = *t;
    log->n++;
}

static Order mk(OrderId id, int owner, Side side, Price price, Qty qty)
{
    Order o = {.id = id, .owner = owner, .side = side, .price = price, .qty = qty, .flags = 0};
    return o;
}

static void test_empty_book(void)
{
    OrderBook *b = book_create();
    CHECK(b != NULL);
    if (b == NULL) return;
    Price p = 123;
    Qty   q = 456;
    CHECK(book_best_bid(b, &p, &q) == 0);
    CHECK(book_best_ask(b, &p, &q) == 0);
    CHECK(book_order_count(b) == 0);
    book_destroy(b);
    book_destroy(NULL);
}

static void test_invalid_orders(void)
{
    OrderBook *b = book_create();
    if (b == NULL) return;
    Order bad_qty   = mk(1, 0, SIDE_BUY, 100, 0);
    Order bad_price = mk(2, 0, SIDE_BUY, 0, 10);
    Order bad_side  = mk(3, 0, (Side)'X', 100, 10);
    Order good      = mk(4, 0, SIDE_BUY, 100, 10);
    CHECK(book_submit(b, &bad_qty, NULL, NULL, NULL) == BOOK_INVALID);
    CHECK(book_submit(b, &bad_price, NULL, NULL, NULL) == BOOK_INVALID);
    CHECK(book_submit(b, &bad_side, NULL, NULL, NULL) == BOOK_INVALID);
    CHECK(book_submit(b, NULL, NULL, NULL, NULL) == BOOK_INVALID);
    CHECK(book_submit(NULL, &good, NULL, NULL, NULL) == BOOK_INVALID);
    CHECK(book_order_count(b) == 0);
    book_destroy(b);
}

static void test_rest_without_crossing(void)
{
    OrderBook *b = book_create();
    if (b == NULL) return;
    TradeLog log = {.n = 0};
    Qty      rested = 0;
    Order    buy    = mk(1, 0, SIDE_BUY, 1000, 100);
    Order    sell   = mk(2, 1, SIDE_SELL, 1010, 50);

    CHECK(book_submit(b, &buy, record, &log, &rested) == BOOK_OK);
    CHECK(rested == 100);
    CHECK(book_submit(b, &sell, record, &log, &rested) == BOOK_OK);
    CHECK(rested == 50);
    CHECK(log.n == 0);

    Price p;
    Qty   q;
    CHECK(book_best_bid(b, &p, &q) == 1 && p == 1000 && q == 100);
    CHECK(book_best_ask(b, &p, &q) == 1 && p == 1010 && q == 50);
    CHECK(book_order_count(b) == 2);
    book_destroy(b);
}

static void test_full_match_at_resting_price(void)
{
    OrderBook *b = book_create();
    if (b == NULL) return;
    TradeLog log = {.n = 0};
    Qty      rested = 99;
    Order    sell   = mk(7, 1, SIDE_SELL, 1000, 50);
    Order    buy    = mk(8, 2, SIDE_BUY, 1200, 50); /* willing to pay more */

    book_submit(b, &sell, record, &log, NULL);
    CHECK(book_submit(b, &buy, record, &log, &rested) == BOOK_OK);
    CHECK(rested == 0);
    CHECK(log.n == 1);
    if (log.n >= 1) {
        CHECK(log.t[0].price == 1000); /* the resting price, not 1200 */
        CHECK(log.t[0].qty == 50);
        CHECK(log.t[0].buy_id == 8 && log.t[0].sell_id == 7);
        CHECK(log.t[0].buy_owner == 2 && log.t[0].sell_owner == 1);
        CHECK(log.t[0].aggressor == SIDE_BUY);
    }
    CHECK(book_order_count(b) == 0);
    CHECK(book_best_bid(b, NULL, NULL) == 0);
    CHECK(book_best_ask(b, NULL, NULL) == 0);
    book_destroy(b);
}

static void test_sweep_several_levels(void)
{
    OrderBook *b = book_create();
    if (b == NULL) return;
    TradeLog log = {.n = 0};
    Qty      rested = 0;
    Order    s1 = mk(1, 1, SIDE_SELL, 1020, 30);
    Order    s2 = mk(2, 1, SIDE_SELL, 1000, 30);
    Order    s3 = mk(3, 1, SIDE_SELL, 1010, 30);
    book_submit(b, &s1, record, &log, NULL);
    book_submit(b, &s2, record, &log, NULL);
    book_submit(b, &s3, record, &log, NULL);

    Order buy = mk(4, 2, SIDE_BUY, 1010, 70);
    CHECK(book_submit(b, &buy, record, &log, &rested) == BOOK_OK);
    CHECK(log.n == 2);
    if (log.n >= 2) {
        CHECK(log.t[0].price == 1000 && log.t[0].qty == 30 && log.t[0].sell_id == 2);
        CHECK(log.t[1].price == 1010 && log.t[1].qty == 30 && log.t[1].sell_id == 3);
    }
    CHECK(rested == 10); /* 1020 is above the limit: the rest becomes a bid */

    Price p;
    Qty   q;
    CHECK(book_best_bid(b, &p, &q) == 1 && p == 1010 && q == 10);
    CHECK(book_best_ask(b, &p, &q) == 1 && p == 1020 && q == 30);
    CHECK(book_order_count(b) == 2);
    book_destroy(b);
}

static void test_time_priority(void)
{
    OrderBook *b = book_create();
    if (b == NULL) return;
    TradeLog log = {.n = 0};
    Order    first  = mk(1, 1, SIDE_BUY, 500, 40);
    Order    second = mk(2, 2, SIDE_BUY, 500, 40);
    book_submit(b, &first, record, &log, NULL);
    book_submit(b, &second, record, &log, NULL);

    Price p;
    Qty   q;
    CHECK(book_best_bid(b, &p, &q) == 1 && p == 500 && q == 80); /* total at the level */

    Order sell = mk(3, 3, SIDE_SELL, 500, 50);
    book_submit(b, &sell, record, &log, NULL);
    CHECK(log.n == 2);
    if (log.n >= 2) {
        CHECK(log.t[0].buy_id == 1 && log.t[0].qty == 40);
        CHECK(log.t[1].buy_id == 2 && log.t[1].qty == 10);
        CHECK(log.t[0].aggressor == SIDE_SELL);
    }
    CHECK(book_best_bid(b, &p, &q) == 1 && p == 500 && q == 30);
    CHECK(book_order_count(b) == 1);
    book_destroy(b);
}

static void test_ioc_never_rests(void)
{
    OrderBook *b = book_create();
    if (b == NULL) return;
    TradeLog log = {.n = 0};
    Qty      rested = 99;
    Order    sell   = mk(1, 1, SIDE_SELL, 1000, 20);
    book_submit(b, &sell, record, &log, NULL);

    Order ioc = mk(2, 2, SIDE_BUY, 1000, 50);
    ioc.flags = ORDER_IOC;
    CHECK(book_submit(b, &ioc, record, &log, &rested) == BOOK_OK);
    CHECK(log.n == 1 && log.t[0].qty == 20);
    CHECK(rested == 0);
    CHECK(book_order_count(b) == 0);
    CHECK(book_best_bid(b, NULL, NULL) == 0);
    book_destroy(b);
}

static void test_cancel(void)
{
    OrderBook *b = book_create();
    if (b == NULL) return;
    Order a  = mk(10, 1, SIDE_SELL, 1000, 100);
    Order c  = mk(11, 1, SIDE_SELL, 1005, 100);
    Order hit = mk(12, 2, SIDE_BUY, 1000, 30);
    book_submit(b, &a, NULL, NULL, NULL);
    book_submit(b, &c, NULL, NULL, NULL);
    book_submit(b, &hit, NULL, NULL, NULL); /* a: 70 left */

    Qty cancelled = 0;
    CHECK(book_cancel(b, 10, &cancelled) == BOOK_OK);
    CHECK(cancelled == 70);
    CHECK(book_cancel(b, 10, &cancelled) == BOOK_NOT_FOUND);
    CHECK(book_cancel(b, 999, NULL) == BOOK_NOT_FOUND);

    Price p;
    Qty   q;
    CHECK(book_best_ask(b, &p, &q) == 1 && p == 1005 && q == 100);
    CHECK(book_order_count(b) == 1);
    CHECK(book_cancel(b, 11, NULL) == BOOK_OK);
    CHECK(book_best_ask(b, NULL, NULL) == 0);
    CHECK(book_order_count(b) == 0);
    book_destroy(b);
}

static void test_duplicate_id(void)
{
    OrderBook *b = book_create();
    if (b == NULL) return;
    Order o   = mk(5, 1, SIDE_BUY, 900, 10);
    Order dup = mk(5, 2, SIDE_SELL, 2000, 10);
    CHECK(book_submit(b, &o, NULL, NULL, NULL) == BOOK_OK);
    CHECK(book_submit(b, &dup, NULL, NULL, NULL) == BOOK_DUPLICATE_ID);
    CHECK(book_order_count(b) == 1);
    book_destroy(b);
}

/* Thousands of orders: growth, many levels, and no leaks (ASan checks at exit). */
static void test_many_orders(void)
{
    OrderBook *b = book_create();
    if (b == NULL) return;
    TradeLog log = {.n = 0};
    OrderId  id  = 1;
    for (Price p = 1; p <= 2000; p++) {
        Order o1 = mk(id++, 1, SIDE_BUY, p, 1);
        Order o2 = mk(id++, 1, SIDE_BUY, p, 2);
        book_submit(b, &o1, NULL, NULL, NULL);
        book_submit(b, &o2, NULL, NULL, NULL);
    }
    CHECK(book_order_count(b) == 4000);

    Price p;
    Qty   q;
    CHECK(book_best_bid(b, &p, &q) == 1 && p == 2000 && q == 3);

    Order sweep = mk(id++, 2, SIDE_SELL, 1001, 100000);
    Qty   rested = 0;
    CHECK(book_submit(b, &sweep, record, &log, &rested) == BOOK_OK);
    CHECK(log.n == 2000); /* levels 2000 down to 1001, two orders each */
    CHECK(rested == 100000 - 3000);
    CHECK(book_best_bid(b, &p, &q) == 1 && p == 1000);
    CHECK(book_best_ask(b, &p, &q) == 1 && p == 1001);
    CHECK(book_order_count(b) == 2001);
    book_destroy(b); /* frees everything still resting */
}

int main(void)
{
    test_empty_book();
    test_invalid_orders();
    test_rest_without_crossing();
    test_full_match_at_resting_price();
    test_sweep_several_levels();
    test_time_priority();
    test_ioc_never_rests();
    test_cancel();
    test_duplicate_id();
    test_many_orders();
    return CP1_TEST_REPORT();
}
