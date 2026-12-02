/* Tests for the bot core and strategies. The last tests wire bots straight
 * into the real engine (no network) and check what the tournament grades:
 * the bot's position and cash equal the exchange's. */
#include <stdlib.h>
#include <string.h>

#include "bot.h"
#include "engine.h"
#include "test.h"

/* ---- a fake exchange that just records what the bot sends ------------- */

typedef struct {
    Message m[256];
    int n;
} Sink;

static int sink_send(const Message *m, void *ctx) {
    Sink *s = ctx;
    if (s->n < 256) s->m[s->n++] = *m;
    return 1;
}

static BotParams params(void) {
    BotParams p;
    memset(&p, 0, sizeof p);
    p.interval_ms = 100;
    p.qty = 10;
    p.max_pos = 100;
    p.spread = 5;
    p.skew = 2;
    p.price = 10000;
    p.count = 1;
    p.seed = 42;
    return p;
}

static Message fill(uint32_t id, char side, Qty qty, Price price, Qty left) {
    Message f = {0};
    f.type = MSG_FILL;
    f.side = (uint8_t)side;
    f.id = id;
    strcpy(f.symbol, "ACME");
    f.qty = qty;
    f.price = price;
    f.qty2 = left;
    return f;
}

static Message simple(uint8_t type, uint32_t id) {
    Message m = {0};
    m.type = type;
    m.id = id;
    strcpy(m.symbol, "ACME");
    return m;
}

static Message md(uint8_t type, uint32_t seq) {
    Message m = {0};
    m.type = type;
    m.id = seq;
    strcpy(m.symbol, "ACME");
    return m;
}

/* ---- core --------------------------------------------------------------- */

/* Orders are well formed, ids go up and are never reused. */
static void test_orders_well_formed(void) {
    Sink s = {0};
    Bot b;
    BotParams p = params();
    bot_init(&b, "ana", "ACME", &p, NULL, sink_send, &s);
    CHECK_EQ(bot_buy(&b, 10, 10001, 0), 1);
    CHECK_EQ(bot_sell(&b, 5, 10002, ORDER_IOC), 2);
    CHECK_EQ(bot_buy(&b, 0, 10001, 0), 0);      /* qty 0: not sent */
    CHECK_EQ(bot_buy(&b, 1, 0, 0), 0);          /* price 0: not sent */
    CHECK_EQ(bot_buy(&b, 1, 1, 0x02), 0);       /* bad flag: not sent */
    CHECK_EQ(s.n, 2);
    CHECK_EQ(s.m[0].type, MSG_NEW_ORDER);
    CHECK_EQ(s.m[0].side, 'B');
    CHECK(strcmp(s.m[0].symbol, "ACME") == 0);
    CHECK_EQ(s.m[1].side, 'S');
    CHECK_EQ(s.m[1].flags, ORDER_IOC);
    bot_on_message(&b, &(Message){.type = MSG_CANCELLED, .id = 2});
    CHECK_EQ(bot_buy(&b, 1, 1, 0), 3);          /* 2 is free but we never reuse */
}

/* Position and cash come from FILLs only, including partial fills. */
static void test_accounting_from_fills(void) {
    Sink s = {0};
    Bot b;
    BotParams p = params();
    bot_init(&b, "dana", "ACME", &p, NULL, sink_send, &s);
    ClientOrderId id = bot_buy(&b, 180, 10003, 0);
    bot_on_message(&b, &(Message){.type = MSG_ACK, .id = id});
    Message f1 = fill(id, 'B', 100, 10001, 80);
    Message f2 = fill(id, 'B', 50, 10001, 30);
    Message f3 = fill(id, 'B', 30, 10003, 0);
    bot_on_message(&b, &f1);
    CHECK_EQ(b.norders, 1);
    CHECK_EQ(b.orders[0].open, 80);
    bot_on_message(&b, &f2);
    bot_on_message(&b, &f3);
    CHECK_EQ(b.norders, 0);                 /* fully filled */
    CHECK_EQ(b.syms[0].position, 180);
    CHECK(b.syms[0].cash == -1800240);      /* the handout's -18002.40 */
    b.syms[0].last = 10003;
    CHECK(bot_pnl(&b, 0) == 300);           /* 3.00 */
    /* Selling short makes the position negative and cash positive. */
    ClientOrderId s1 = bot_sell(&b, 200, 10000, 0);
    Message f4 = fill(s1, 'S', 200, 10000, 0);
    bot_on_message(&b, &f4);
    CHECK_EQ(b.syms[0].position, -20);
    CHECK(b.syms[0].cash == -1800240 + 2000000);
}

/* REJECT and CANCELLED remove the order; a CANCEL is sent only once. */
static void test_order_lifecycle(void) {
    Sink s = {0};
    Bot b;
    BotParams p = params();
    bot_init(&b, "ana", "ACME", &p, NULL, sink_send, &s);
    ClientOrderId a = bot_buy(&b, 1, 100, 0);
    ClientOrderId c = bot_buy(&b, 1, 100, 0);
    Message r = simple(MSG_REJECT, a);
    bot_on_message(&b, &r);
    CHECK_EQ(b.norders, 1);
    CHECK_EQ(b.rejects, 1);
    s.n = 0;
    CHECK_EQ(bot_cancel(&b, c), 1);
    CHECK_EQ(bot_cancel(&b, c), 0);         /* already asked */
    CHECK_EQ(bot_cancel(&b, 999), 0);       /* not ours */
    CHECK_EQ(s.n, 1);
    CHECK_EQ(s.m[0].type, MSG_CANCEL);
    Message x = simple(MSG_CANCELLED, c);
    bot_on_message(&b, &x);
    CHECK_EQ(b.norders, 0);
}

/* S1: gaps in sequence numbers are counted; stale ones ignored. */
static void test_gap_detection(void) {
    Sink s = {0};
    Bot b;
    BotParams p = params();
    bot_init(&b, "ana", "ACME", &p, NULL, sink_send, &s);
    Message q = md(MSG_QUOTE, 17);           /* joined late: first seq is 17 */
    q.price = 9999; q.qty = 300; q.price2 = 10001; q.qty2 = 100;
    bot_on_market_data(&b, &q);
    CHECK_EQ(b.md_gaps, 0);
    CHECK_EQ(b.syms[0].bid, 9999);
    CHECK_EQ(bot_mid(&b, 0), 10000);
    Message t = md(MSG_TRADE, 18);
    t.price = 10001;
    bot_on_market_data(&b, &t);
    CHECK_EQ(b.syms[0].last, 10001);
    Message q2 = md(MSG_QUOTE, 22);          /* 19, 20, 21 lost */
    bot_on_market_data(&b, &q2);
    CHECK_EQ(b.md_gaps, 3);
    Message old = md(MSG_TRADE, 20);         /* late arrival: ignored */
    old.price = 1;
    bot_on_market_data(&b, &old);
    CHECK_EQ(b.md_stale, 1);
    CHECK_EQ(b.syms[0].last, 10001);
}

/* ---- strategies ------------------------------------------------------------ */

/* The market maker quotes both sides around the mid. */
static void test_mm_quotes_both_sides(void) {
    Sink s = {0};
    Bot b;
    BotParams p = params();
    bot_init(&b, "mm", "ACME", &p, strategy_by_name("mm"), sink_send, &s);
    Message q = md(MSG_QUOTE, 1);
    q.price = 9990; q.qty = 10; q.price2 = 10010; q.qty2 = 10;
    bot_on_market_data(&b, &q);
    b.strategy->on_timer(&b);
    CHECK_EQ(s.n, 2);
    CHECK_EQ(s.m[0].side, 'B'); CHECK_EQ(s.m[0].price, 9995);  /* mid 100.00 - 5 */
    CHECK_EQ(s.m[1].side, 'S'); CHECK_EQ(s.m[1].price, 10005);
    s.n = 0;
    b.strategy->on_timer(&b);               /* same prices: leave them alone */
    CHECK_EQ(s.n, 0);
}

/* Holding inventory skews both prices to unload it. */
static void test_mm_skews_with_inventory(void) {
    Sink s = {0};
    Bot b;
    BotParams p = params();
    bot_init(&b, "mm", "ACME", &p, strategy_by_name("mm"), sink_send, &s);
    b.syms[0].bid = 9990;
    b.syms[0].ask = 10010;
    b.syms[0].position = 50;                /* long 50 = 5 lots: shift 5*2 = 10 */
    b.strategy->on_timer(&b);
    CHECK_EQ(s.m[0].price, 9985);           /* bid lower: buy less */
    CHECK_EQ(s.m[1].price, 9995);           /* ask lower: sell sooner */
}

/* A big inventory skew must not make us cross the book and pay the spread:
 * both quotes stay on their own side of the market. */
static void test_mm_never_crosses(void) {
    Sink s = {0};
    Bot b;
    BotParams p = params();
    bot_init(&b, "mm", "ACME", &p, strategy_by_name("mm"), sink_send, &s);
    b.syms[0].bid = 9997;
    b.syms[0].ask = 10003;
    b.syms[0].position = 90;                /* shift 9*2 = 18: ask would be 9987 */
    b.strategy->on_timer(&b);
    CHECK_EQ(s.n, 2);
    CHECK_EQ(s.m[0].side, 'B'); CHECK_EQ(s.m[0].price, 9977);  /* 100.00 - 0.18 - 0.05 */
    CHECK_EQ(s.m[1].side, 'S'); CHECK_EQ(s.m[1].price, 9998);  /* best bid + 1, not 99.87 */
    s.n = 0;
    Bot c;
    bot_init(&c, "mm2", "ACME", &p, strategy_by_name("mm"), sink_send, &s);
    c.syms[0].bid = 9997;
    c.syms[0].ask = 10003;
    c.syms[0].position = -90;               /* short: bid would be 10013 */
    c.strategy->on_timer(&c);
    CHECK_EQ(s.n, 2);
    CHECK_EQ(s.m[0].side, 'B'); CHECK_EQ(s.m[0].price, 10002); /* best ask - 1, not 100.13 */
    CHECK_EQ(s.m[1].side, 'S'); CHECK_EQ(s.m[1].price, 10023); /* 100.00 + 0.18 + 0.05 */
}

/* A 1-tick move with --requote 2 leaves the quotes alone; a 2-tick move replaces them. */
static void test_mm_requote_threshold(void) {
    Sink s = {0};
    Bot b;
    BotParams p = params();
    p.requote = 2;
    bot_init(&b, "mm", "ACME", &p, strategy_by_name("mm"), sink_send, &s);
    b.syms[0].bid = 9990;
    b.syms[0].ask = 10010;                  /* mid 100.00: quotes 99.95 / 100.05 */
    b.strategy->on_timer(&b);
    CHECK_EQ(s.n, 2);
    s.n = 0;
    b.syms[0].bid = 9992;                   /* mid 100.01: off by 1 tick */
    b.strategy->on_timer(&b);
    CHECK_EQ(s.n, 0);
    b.syms[0].bid = 9994;                   /* mid 100.02: off by 2 ticks */
    b.strategy->on_timer(&b);
    CHECK_EQ(s.n, 2);                       /* both cancelled */
    CHECK_EQ(s.m[0].type, MSG_CANCEL);
    CHECK_EQ(s.m[1].type, MSG_CANCEL);
}

/* Before any market data the market maker does not guess a price. */
static void test_mm_waits_for_market(void) {
    Sink s = {0};
    Bot b;
    BotParams p = params();
    bot_init(&b, "mm", "ACME", &p, strategy_by_name("mm"), sink_send, &s);
    b.strategy->on_timer(&b);
    CHECK_EQ(s.n, 0);
}

/* S27: the exchange's limits are not published. After a RISK_LIMIT reject
 * the market maker pauses that side instead of re-sending every tick; the
 * other side keeps quoting, and a fill on the paused side resets it. */
static void test_mm_backs_off_after_risk_reject(void) {
    Sink s = {0};
    Bot b;
    BotParams p = params();
    p.backoff_ms = 60000;                   /* long enough not to expire during the test */
    bot_init(&b, "mm", "ACME", &p, strategy_by_name("mm"), sink_send, &s);
    b.syms[0].bid = 9990;
    b.syms[0].ask = 10010;
    b.strategy->on_timer(&b);               /* bid id 1, ask id 2 */
    CHECK_EQ(s.n, 2);
    Message r = simple(MSG_REJECT, 1);
    r.flags = REJ_RISK_LIMIT;
    bot_on_message(&b, &r);                 /* the bid was refused */
    CHECK_EQ(b.rejects_by_reason[REJ_RISK_LIMIT], 1);
    CHECK_EQ(b.backoff[0], 60000);
    s.n = 0;
    b.strategy->on_timer(&b);
    CHECK_EQ(s.n, 0);                       /* no new bid; the ask is still resting */
    Message again = simple(MSG_REJECT, 2);  /* now the ask is refused too */
    again.flags = REJ_PRICE_BAND;
    bot_on_message(&b, &again);
    CHECK_EQ(b.backoff[1], 60000);
    b.strategy->on_timer(&b);
    CHECK_EQ(s.n, 0);                       /* both sides paused */
    Message nf = simple(MSG_REJECT, 99);    /* a NOT_FOUND for a cancel: not a limit */
    nf.flags = REJ_NOT_FOUND;
    bot_on_message(&b, &nf);
    CHECK_EQ(b.backoff[0], 60000);          /* unchanged */
    Message f = fill(7, 'B', 10, 9995, 0);  /* a fill on the buy side resets it */
    bot_on_message(&b, &f);
    CHECK_EQ(b.backoff[0], 0);
}

/* --max-traded: once that many shares have traded, place nothing more. */
static void test_mm_max_traded(void) {
    Sink s = {0};
    Bot b;
    BotParams p = params();
    p.max_traded = 15;                      /* qty is 10 */
    bot_init(&b, "mm", "ACME", &p, strategy_by_name("mm"), sink_send, &s);
    b.syms[0].bid = 9990;
    b.syms[0].ask = 10010;
    b.strategy->on_timer(&b);
    CHECK_EQ(s.n, 2);                       /* 0 + 10 <= 15: both sides */
    Message f1 = fill(1, 'B', 10, 9995, 0);
    bot_on_message(&b, &f1);
    CHECK_EQ(b.traded, 10);
    s.n = 0;
    b.strategy->on_timer(&b);
    int new_orders = 0;                     /* a CANCEL may move the ask; no NEW order */
    for (int k = 0; k < s.n; k++) {
        new_orders += s.m[k].type == MSG_NEW_ORDER;
    }
    CHECK_EQ(new_orders, 0);                /* 10 + 10 > 15: nothing new */
}

/* S27: the bot keeps its own trade ledger, one flushed line per FILL. */
static void test_ledger(void) {
    Sink s = {0};
    Bot b;
    BotParams p = params();
    bot_init(&b, "ana", "ACME", &p, NULL, sink_send, &s);
    FILE *f = tmpfile();
    CHECK(f != NULL);
    if (f == NULL) return;
    CHECK_EQ(bot_set_ledger(&b, f), 0);
    Message f1 = fill(3, 'B', 40, 10001, 0);
    Message f2 = fill(4, 'S', 15, 10003, 5);
    bot_on_message(&b, &f1);
    bot_on_message(&b, &f2);
    rewind(f);
    char line[256];
    CHECK(fgets(line, sizeof line, f) != NULL);
    CHECK(strcmp(line, "n,time_ms,symbol,side,price,qty,order_id,position,cash\n") == 0);
    CHECK(fgets(line, sizeof line, f) != NULL);
    CHECK(strstr(line, ",ACME,B,100.01,40,3,40,-4000.40\n") != NULL);
    CHECK(strncmp(line, "1,", 2) == 0);
    CHECK(fgets(line, sizeof line, f) != NULL);
    CHECK(strstr(line, ",ACME,S,100.03,15,4,25,-2499.95\n") != NULL);
    CHECK(fgets(line, sizeof line, f) == NULL);  /* exactly two fills */
    CHECK_EQ(b.ledger_rows, 2);
    fclose(f);
}

/* At the position limit, the side that would add to it is not quoted. */
static void test_mm_respects_limit(void) {
    Sink s = {0};
    Bot b;
    BotParams p = params();
    bot_init(&b, "mm", "ACME", &p, strategy_by_name("mm"), sink_send, &s);
    b.syms[0].bid = 9990;                   /* the market is visible */
    b.syms[0].ask = 10010;
    b.syms[0].position = 95;                /* +10 would be 105 > 100 */
    b.strategy->on_timer(&b);
    CHECK_EQ(s.n, 1);
    CHECK_EQ(s.m[0].side, 'S');
}

static void test_strategy_table(void) {
    CHECK(strategy_by_name("mm") != NULL);
    CHECK(strategy_by_name("random") != NULL);
    CHECK(strategy_by_name("buy") != NULL);
    CHECK(strategy_by_name("nope") == NULL);
}

/* ---- bots wired to the real engine ------------------------------------------ */

#define NBOTS 4

typedef struct {
    Engine *e;
    Bot bots[NBOTS];
    uint32_t conn[NBOTS];
} World;

static World *g_world;

/* Bot -> engine: deliver as an EV_MESSAGE from the bot's connection. */
static int to_engine(const Message *m, void *ctx) {
    uint32_t conn = (uint32_t)(uintptr_t)ctx;
    Event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = EV_MESSAGE;
    ev.conn = conn;
    ev.msg = *m;
    engine_handle(g_world->e, &ev);
    return 1;
}

/* Engine -> bot (TCP). */
static void to_bot(uint32_t conn, const Message *m, void *ctx) {
    (void)ctx;
    bot_on_message(&g_world->bots[conn], m); /* the LOGIN ACK (id 0) is simply ignored */
}

/* Engine -> every bot (UDP); bot 3 "loses" every 7th datagram. */
static void to_subs(const NetAddr *to, const Message *m, void *ctx) {
    (void)to;
    (void)ctx;
    for (int i = 0; i < NBOTS; i++) {
        if (i == 3 && m->id % 7 == 0) continue;
        bot_on_market_data(&g_world->bots[i], m);
    }
}

static void test_bots_match_exchange_books(void) {
    World *w = calloc(1, sizeof *w);
    g_world = w;
    w->e = malloc(sizeof *w->e);
    EngineConfig cfg;
    memset(&cfg, 0, sizeof cfg);
    strcpy(cfg.symbols[0].name, "ACME");
    cfg.symbols[0].ref = 10000;
    cfg.nsymbols = 1;
    cfg.max_pos = 100;
    EngineIO io = {to_bot, NULL, to_subs, NULL};
    engine_init(w->e, &cfg, &io, NULL, NULL);

    const char *names[NBOTS] = {"mm1", "mm2", "rnd1", "rnd2"};
    const char *strat[NBOTS] = {"mm", "mm", "random", "random"};
    for (uint32_t i = 0; i < NBOTS; i++) {
        BotParams p = params();
        p.seed = 1000 + i;
        p.spread = 3 + i;
        bot_init(&w->bots[i], names[i], "ACME", &p, strategy_by_name(strat[i]),
                 to_engine, (void *)(uintptr_t)i);
        Event c = {.type = EV_CONNECT, .conn = i};
        engine_handle(w->e, &c);
        Message login = {0};
        login.type = MSG_LOGIN;
        strcpy(login.symbol, names[i]);
        to_engine(&login, (void *)(uintptr_t)i);
    }
    Event sub = {.type = EV_SUBSCRIBE};
    sub.msg.type = MSG_SUBSCRIBE;
    engine_handle(w->e, &sub);

    for (int tick = 0; tick < 2000; tick++) {
        Bot *b = &w->bots[tick % NBOTS];
        b->strategy->on_timer(b);
    }
    for (int i = 0; i < NBOTS; i++) {
        bot_cancel_all(&w->bots[i]);
    }

    uint64_t total_fills = 0;
    for (int i = 0; i < NBOTS; i++) {
        const Account *a = engine_account(w->e, names[i]);
        CHECK(a != NULL);
        CHECK(a->position[0] == w->bots[i].syms[0].position);
        CHECK(a->cash[0] == w->bots[i].syms[0].cash);
        CHECK(a->position[0] <= 100 && a->position[0] >= -100);
        CHECK_EQ(w->bots[i].norders, 0);
        total_fills += w->bots[i].fills;
    }
    CHECK(total_fills > 50);            /* they really traded */
    CHECK(w->bots[3].md_gaps > 0);      /* the lossy one noticed */
    CHECK_EQ(w->bots[0].md_gaps, 0);
    engine_destroy(w->e);
    free(w->e);
    free(w);
}

int main(void) {
    RUN(test_orders_well_formed);
    RUN(test_accounting_from_fills);
    RUN(test_order_lifecycle);
    RUN(test_gap_detection);
    RUN(test_mm_quotes_both_sides);
    RUN(test_mm_never_crosses);
    RUN(test_mm_waits_for_market);
    RUN(test_mm_requote_threshold);
    RUN(test_mm_backs_off_after_risk_reject);
    RUN(test_mm_max_traded);
    RUN(test_ledger);
    RUN(test_mm_skews_with_inventory);
    RUN(test_mm_respects_limit);
    RUN(test_strategy_table);
    RUN(test_bots_match_exchange_books);
    return TEST_SUMMARY();
}
