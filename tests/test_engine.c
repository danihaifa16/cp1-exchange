/* Tests for engine.c, with a fake "network" that records every message. */
#include <stdlib.h>
#include <string.h>

#include "engine.h"
#include "test.h"

/* ---- fake network ---------------------------------------------------- */

typedef struct {
    uint32_t conn;
    Message msg;
} Sent;

typedef struct {
    Sent s[256];
    int n;
} Outbox;

/* SendFn for tests: record (conn, msg) instead of using a socket. */
static void fake_send(uint32_t conn, const Message *m, void *ctx) {
    Outbox *o = ctx;
    if (o->n < 256) {
        o->s[o->n].conn = conn;
        o->s[o->n].msg = *m;
        o->n++;
    }
}

/* Count messages of `type` sent to `conn`. */
static int count(const Outbox *o, uint32_t conn, uint8_t type) {
    int k = 0;
    for (int i = 0; i < o->n; i++) {
        if (o->s[i].conn == conn && o->s[i].msg.type == type) {
            k++;
        }
    }
    return k;
}

/* Index of the first message of `type` to `conn`, or -1. */
static int first(const Outbox *o, uint32_t conn, uint8_t type) {
    for (int i = 0; i < o->n; i++) {
        if (o->s[i].conn == conn && o->s[i].msg.type == type) {
            return i;
        }
    }
    return -1;
}

/* Feed events to the engine. */
static void connect_client(Engine *e, uint32_t conn) {
    Event ev = {.type = EV_CONNECT, .conn = conn};
    engine_handle(e, &ev);
}

static void disconnect_client(Engine *e, uint32_t conn) {
    Event ev = {.type = EV_DISCONNECT, .conn = conn};
    engine_handle(e, &ev);
}

static void tick(Engine *e) {
    Event ev = {.type = EV_TICK};
    engine_handle(e, &ev);
}

static void order(Engine *e, uint32_t conn, OrderId id, Side side, Price p, Qty q, uint8_t flags) {
    Event ev = {.type = EV_MESSAGE, .conn = conn};
    ev.msg.type = MSG_NEW_ORDER;
    ev.msg.side = (uint8_t)side;
    ev.msg.flags = flags;
    strcpy(ev.msg.symbol, "AAPL");
    ev.msg.order_id = id;
    ev.msg.price = p;
    ev.msg.qty = q;
    engine_handle(e, &ev);
}

static void cancel(Engine *e, uint32_t conn, OrderId id) {
    Event ev = {.type = EV_MESSAGE, .conn = conn};
    ev.msg.type = MSG_CANCEL;
    strcpy(ev.msg.symbol, "AAPL");
    ev.msg.order_id = id;
    engine_handle(e, &ev);
}

/* Count lines in a FILE we wrote to (rewinds it). */
static int csv_lines(FILE *f, char *last, size_t last_size) {
    rewind(f);
    char line[256];
    int n = 0;
    while (fgets(line, sizeof line, f) != NULL) {
        n++;
        if (last != NULL) {
            snprintf(last, last_size, "%s", line);
        }
    }
    fseek(f, 0, SEEK_END); /* back to the end so the engine keeps appending */
    return n;
}

/* ---- tests ----------------------------------------------------------- */

/* A resting order gets exactly one ACK, nothing else. */
static void test_ack(void) {
    Outbox out = {0};
    Engine e;
    engine_init(&e, fake_send, &out, NULL, NULL);
    connect_client(&e, 1);
    order(&e, 1, 5, SIDE_BUY, 10000, 10, 0);
    CHECK_EQ(out.n, 1);
    CHECK_EQ(out.s[0].msg.type, MSG_ACK);
    CHECK(out.s[0].msg.order_id == 5);
    engine_destroy(&e);
}

/* A trade: ACK then FILL for the aggressor, FILL for the resting side,
 * one CSV line with the right values. */
static void test_trade_fills_and_csv(void) {
    Outbox out = {0};
    FILE *csv = tmpfile();
    Engine e;
    engine_init(&e, fake_send, &out, csv, NULL);
    connect_client(&e, 1);
    connect_client(&e, 2);
    order(&e, 1, 11, SIDE_SELL, 10000, 10, 0);
    order(&e, 2, 22, SIDE_BUY, 10100, 4, 0);

    CHECK_EQ(count(&out, 2, MSG_ACK), 1);
    CHECK_EQ(count(&out, 2, MSG_FILL), 1);
    CHECK(first(&out, 2, MSG_ACK) < first(&out, 2, MSG_FILL)); /* ACK first */
    CHECK_EQ(count(&out, 1, MSG_FILL), 1);

    const Message *buyer = &out.s[first(&out, 2, MSG_FILL)].msg;
    CHECK(buyer->order_id == 22);
    CHECK_EQ(buyer->side, SIDE_BUY);
    CHECK_EQ(buyer->price, 10000); /* resting price */
    CHECK_EQ(buyer->qty, 4);
    CHECK_EQ(buyer->aux, 0);       /* buyer fully filled */
    const Message *seller = &out.s[first(&out, 1, MSG_FILL)].msg;
    CHECK(seller->order_id == 11);
    CHECK_EQ(seller->aux, 6);      /* seller still has 6 open */

    char last[256] = "";
    CHECK_EQ(csv_lines(csv, last, sizeof last), 2); /* header + 1 trade */
    CHECK(strcmp(last, "1,AAPL,10000,4,2,22,1,11,BUY\n") == 0);
    engine_destroy(&e);
    fclose(csv);
}

/* Invalid orders are rejected with the right reason, never ACKed. */
static void test_rejects(void) {
    Outbox out = {0};
    Engine e;
    engine_init(&e, fake_send, &out, NULL, NULL);
    connect_client(&e, 1);
    order(&e, 1, 1, SIDE_BUY, 10000, 0, 0);
    CHECK_EQ(out.s[out.n - 1].msg.type, MSG_REJECT);
    CHECK_EQ(out.s[out.n - 1].msg.reason, REJECT_BAD_QTY);
    order(&e, 1, 2, SIDE_BUY, 10000, 5, 0);
    order(&e, 1, 2, SIDE_BUY, 10000, 5, 0); /* same id again */
    CHECK_EQ(out.s[out.n - 1].msg.reason, REJECT_DUPLICATE_ID);

    Event ev = {.type = EV_MESSAGE, .conn = 1};
    ev.msg.type = MSG_NEW_ORDER;
    strcpy(ev.msg.symbol, "aa pl");          /* lower case + space: invalid */
    ev.msg.price = 1;
    ev.msg.qty = 1;
    engine_handle(&e, &ev);
    CHECK_EQ(out.s[out.n - 1].msg.reason, REJECT_BAD_SYMBOL);

    ev.msg.type = MSG_FILL;                  /* clients may not send FILL */
    engine_handle(&e, &ev);
    CHECK_EQ(out.s[out.n - 1].msg.reason, REJECT_BAD_TYPE);
    ev.bad_type = true;                      /* undecodable type byte */
    engine_handle(&e, &ev);
    CHECK_EQ(out.s[out.n - 1].msg.reason, REJECT_BAD_TYPE);
    CHECK_EQ(count(&out, 1, MSG_ACK), 1);
    engine_destroy(&e);
}

/* Only MAX_SYMBOLS different symbols fit. */
static void test_symbol_limit(void) {
    Outbox out = {0};
    Engine e;
    engine_init(&e, fake_send, &out, NULL, NULL);
    connect_client(&e, 1);
    for (int i = 0; i <= MAX_SYMBOLS; i++) {
        Event ev = {.type = EV_MESSAGE, .conn = 1};
        ev.msg.type = MSG_NEW_ORDER;
        snprintf(ev.msg.symbol, sizeof ev.msg.symbol, "S%d", i);
        ev.msg.order_id = (OrderId)i;
        ev.msg.price = 100;
        ev.msg.qty = 1;
        engine_handle(&e, &ev);
    }
    CHECK_EQ(count(&out, 1, MSG_ACK), MAX_SYMBOLS);
    CHECK_EQ(out.s[out.n - 1].msg.reason, REJECT_BAD_SYMBOL);
    engine_destroy(&e);
}

/* IOC leftover -> CANCELED with the unfilled quantity, after the FILL. */
static void test_ioc_canceled(void) {
    Outbox out = {0};
    Engine e;
    engine_init(&e, fake_send, &out, NULL, NULL);
    connect_client(&e, 1);
    connect_client(&e, 2);
    order(&e, 1, 1, SIDE_SELL, 10000, 3, 0);
    order(&e, 2, 1, SIDE_BUY, 10000, 10, ORDER_IOC);
    int c = first(&out, 2, MSG_CANCELED);
    CHECK(c >= 0);
    CHECK_EQ(out.s[c].msg.qty, 7);
    CHECK(first(&out, 2, MSG_FILL) < c);
    CHECK(engine_find_book(&e, "AAPL")->bids == NULL); /* nothing rested */
    engine_destroy(&e);
}

/* Cancel: own order works, unknown/foreign order is rejected. */
static void test_cancel(void) {
    Outbox out = {0};
    Engine e;
    engine_init(&e, fake_send, &out, NULL, NULL);
    connect_client(&e, 1);
    connect_client(&e, 2);
    order(&e, 1, 9, SIDE_BUY, 10000, 10, 0);
    cancel(&e, 2, 9); /* not yours */
    CHECK_EQ(out.s[out.n - 1].msg.type, MSG_REJECT);
    CHECK_EQ(out.s[out.n - 1].msg.reason, REJECT_UNKNOWN_ORDER);
    cancel(&e, 1, 9);
    CHECK_EQ(out.s[out.n - 1].msg.type, MSG_CANCELED);
    CHECK_EQ(out.s[out.n - 1].msg.qty, 10);
    cancel(&e, 1, 9); /* already gone */
    CHECK_EQ(out.s[out.n - 1].msg.reason, REJECT_UNKNOWN_ORDER);
    engine_destroy(&e);
}

/* Cancel-on-disconnect: a departed client's orders can no longer trade. */
static void test_cancel_on_disconnect(void) {
    Outbox out = {0};
    FILE *csv = tmpfile();
    Engine e;
    engine_init(&e, fake_send, &out, csv, NULL);
    connect_client(&e, 1);
    connect_client(&e, 2);
    order(&e, 1, 1, SIDE_SELL, 10000, 5, 0);
    order(&e, 1, 2, SIDE_SELL, 10100, 5, 0);
    disconnect_client(&e, 1);
    Book *b = engine_find_book(&e, "AAPL");
    CHECK(b->asks == NULL);
    out.n = 0;
    order(&e, 2, 1, SIDE_BUY, 20000, 10, 0); /* would have crossed both */
    CHECK_EQ(count(&out, 2, MSG_FILL), 0);
    CHECK_EQ(out.n, 1);                      /* just the ACK */
    CHECK_EQ(csv_lines(csv, NULL, 0), 1);    /* header only */
    engine_destroy(&e);
    fclose(csv);
}

/* TICK broadcasts BOOK to every connected client, only when it changed. */
static void test_tick_market_data(void) {
    Outbox out = {0};
    Engine e;
    engine_init(&e, fake_send, &out, NULL, NULL);
    connect_client(&e, 1);
    connect_client(&e, 2);
    order(&e, 1, 1, SIDE_BUY, 9900, 10, 0);
    order(&e, 1, 2, SIDE_SELL, 10100, 7, 0);
    out.n = 0;
    tick(&e);
    CHECK_EQ(out.n, 2); /* one BOOK per client */
    const Message *m = &out.s[0].msg;
    CHECK_EQ(m->type, MSG_BOOK);
    CHECK(strcmp(m->symbol, "AAPL") == 0);
    CHECK_EQ(m->price, 9900);
    CHECK_EQ(m->qty, 10);
    CHECK_EQ(m->aux, 10100);
    CHECK(m->order_id == 7);
    out.n = 0;
    tick(&e);
    CHECK_EQ(out.n, 0); /* unchanged: nothing sent */

    /* A late joiner immediately gets the current picture. */
    connect_client(&e, 3);
    CHECK_EQ(count(&out, 3, MSG_BOOK), 1);
    engine_destroy(&e);
}

/* Nothing is ever sent to a client that is not connected. */
static void test_no_send_to_disconnected(void) {
    Outbox out = {0};
    Engine e;
    engine_init(&e, fake_send, &out, NULL, NULL);
    connect_client(&e, 1);
    order(&e, 1, 1, SIDE_BUY, 100, 1, 0);
    disconnect_client(&e, 1);
    out.n = 0;
    tick(&e);
    order(&e, 1, 2, SIDE_BUY, 100, 1, 0); /* stray late message */
    CHECK_EQ(out.n, 0);
    engine_destroy(&e);
}

int main(void) {
    RUN(test_ack);
    RUN(test_trade_fills_and_csv);
    RUN(test_rejects);
    RUN(test_symbol_limit);
    RUN(test_ioc_canceled);
    RUN(test_cancel);
    RUN(test_cancel_on_disconnect);
    RUN(test_tick_market_data);
    RUN(test_no_send_to_disconnected);
    return TEST_SUMMARY();
}
