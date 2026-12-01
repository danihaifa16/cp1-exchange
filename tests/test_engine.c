/* Tests for engine.c, one group per rule in handout section 5 plus S2-S4
 * and X6. The network is faked: every message is recorded. */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>

#include "engine.h"
#include "test.h"

/* ---- fake network ---------------------------------------------------- */

typedef struct {
    uint32_t conn; /* TCP: connection; UDP: subscriber port */
    Message msg;
} Sent;

typedef struct {
    Sent tcp[512];
    int ntcp;
    Sent udp[512];
    int nudp;
    int closed[MAX_CLIENTS];
} Net;

static void fake_send(uint32_t conn, const Message *m, void *ctx) {
    Net *n = ctx;
    if (n->ntcp < 512) n->tcp[n->ntcp++] = (Sent){conn, *m};
}

static void fake_close(uint32_t conn, void *ctx) {
    Net *n = ctx;
    n->closed[conn]++;
}

static void fake_publish(const NetAddr *to, const Message *m, void *ctx) {
    Net *n = ctx;
    const struct sockaddr_in *a = (const struct sockaddr_in *)&to->addr;
    if (n->nudp < 512) n->udp[n->nudp++] = (Sent){ntohs(a->sin_port), *m};
}

/* A fresh engine on the heap (it is ~100 KB). */
static Engine *start(Net *net, const char *symbols[], const Price refs[], int nsym,
                     Qty max_qty, int64_t max_pos, bool stp, FILE *trades) {
    memset(net, 0, sizeof *net);
    EngineConfig cfg;
    memset(&cfg, 0, sizeof cfg);
    for (int i = 0; i < nsym; i++) {
        snprintf(cfg.symbols[i].name, sizeof cfg.symbols[i].name, "%s", symbols[i]);
        cfg.symbols[i].ref = refs ? refs[i] : 0;
    }
    cfg.nsymbols = nsym;
    cfg.max_order_qty = max_qty;
    cfg.max_pos = max_pos;
    cfg.self_trade_prevention = stp;
    EngineIO io = {fake_send, fake_close, fake_publish, net};
    Engine *e = malloc(sizeof *e);
    engine_init(e, &cfg, &io, trades, NULL);
    return e;
}

static const char *ACME_ONLY[] = {"ACME"};

static Engine *start_acme(Net *net) {
    return start(net, ACME_ONLY, NULL, 1, 0, 0, false, NULL);
}

static void stop(Engine *e) {
    engine_destroy(e);
    free(e);
}

/* ---- event helpers ---------------------------------------------------- */

static void ev_connect(Engine *e, uint32_t c) {
    Event ev = {.type = EV_CONNECT, .conn = c};
    engine_handle(e, &ev);
}

static void ev_disconnect(Engine *e, uint32_t c) {
    Event ev = {.type = EV_DISCONNECT, .conn = c};
    engine_handle(e, &ev);
}

static void ev_msg(Engine *e, uint32_t c, Message m) {
    Event ev = {.type = EV_MESSAGE, .conn = c, .msg = m};
    engine_handle(e, &ev);
}

static void login(Engine *e, uint32_t c, const char *name) {
    Message m = {0};
    m.type = MSG_LOGIN;
    snprintf(m.symbol, sizeof m.symbol, "%s", name);
    ev_msg(e, c, m);
}

static void connect_login(Engine *e, uint32_t c, const char *name) {
    ev_connect(e, c);
    login(e, c, name);
}

static void order_sym(Engine *e, uint32_t c, const char *sym, uint32_t id, char side,
                      Price p, Qty q, uint8_t flags) {
    Message m = {0};
    m.type = MSG_NEW_ORDER;
    m.side = (uint8_t)side;
    m.flags = flags;
    m.id = id;
    snprintf(m.symbol, sizeof m.symbol, "%s", sym);
    m.price = p;
    m.qty = q;
    ev_msg(e, c, m);
}

static void order(Engine *e, uint32_t c, uint32_t id, char side, Price p, Qty q, uint8_t flags) {
    order_sym(e, c, "ACME", id, side, p, q, flags);
}

static void cancel(Engine *e, uint32_t c, uint32_t id, const char *sym) {
    Message m = {0};
    m.type = MSG_CANCEL;
    m.id = id;
    snprintf(m.symbol, sizeof m.symbol, "%s", sym);
    ev_msg(e, c, m);
}

static void subscribe(Engine *e, uint16_t port) {
    Event ev = {.type = EV_SUBSCRIBE};
    ev.msg.type = MSG_SUBSCRIBE;
    struct sockaddr_in *a = (struct sockaddr_in *)&ev.from.addr;
    a->sin_family = AF_INET;
    a->sin_port = htons(port);
    a->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ev.from.len = sizeof *a;
    engine_handle(e, &ev);
}

/* The last TCP message to `conn`, or a zeroed one. */
static Message last_to(const Net *n, uint32_t conn) {
    for (int i = n->ntcp - 1; i >= 0; i--) {
        if (n->tcp[i].conn == conn) return n->tcp[i].msg;
    }
    Message z = {0};
    return z;
}

static int count_to(const Net *n, uint32_t conn, uint8_t type) {
    int k = 0;
    for (int i = 0; i < n->ntcp; i++) {
        if (n->tcp[i].conn == conn && n->tcp[i].msg.type == type) k++;
    }
    return k;
}

/* Types of all TCP messages to `conn`, as a string like "AFX". */
static void types_to(const Net *n, uint32_t conn, char *out, size_t size) {
    size_t k = 0;
    for (int i = 0; i < n->ntcp && k + 1 < size; i++) {
        if (n->tcp[i].conn == conn) out[k++] = (char)n->tcp[i].msg.type;
    }
    out[k] = '\0';
}

/* Types of all UDP messages to subscriber `port`, e.g. "QTTQ". */
static void udp_types(const Net *n, uint32_t port, char *out, size_t size) {
    size_t k = 0;
    for (int i = 0; i < n->nudp && k + 1 < size; i++) {
        if (n->udp[i].conn == port) out[k++] = (char)n->udp[i].msg.type;
    }
    out[k] = '\0';
}

/* ---- Rule 1: LOGIN -------------------------------------------------- */

static void test_login_ok_and_ack(void) {
    Net n;
    Engine *e = start_acme(&n);
    connect_login(e, 0, "ana");
    Message a = last_to(&n, 0);
    CHECK_EQ(a.type, MSG_ACK);
    CHECK_EQ(a.id, 0);
    CHECK(strcmp(a.symbol, "ana") == 0);
    CHECK_EQ(n.closed[0], 0);
    stop(e);
}

static void test_login_rejections_close(void) {
    Net n;
    Engine *e = start_acme(&n);
    connect_login(e, 0, "ana");
    connect_login(e, 1, "ana");            /* already connected name */
    CHECK_EQ(last_to(&n, 1).type, MSG_REJECT);
    CHECK_EQ(last_to(&n, 1).flags, REJ_INVALID);
    CHECK_EQ(last_to(&n, 1).id, 0);
    CHECK_EQ(n.closed[1], 1);
    connect_login(e, 2, "");               /* empty name */
    CHECK_EQ(last_to(&n, 2).flags, REJ_INVALID);
    CHECK_EQ(n.closed[2], 1);
    connect_login(e, 3, "a,b");            /* would break the CSVs */
    CHECK_EQ(n.closed[3], 1);
    login(e, 0, "bob");                    /* second LOGIN on a logged-in connection */
    CHECK_EQ(last_to(&n, 0).flags, REJ_INVALID);
    CHECK_EQ(n.closed[0], 1);
    /* After a refused LOGIN, the rest of that connection is ignored. */
    int before = n.ntcp;
    order(e, 1, 1, 'B', 100, 1, 0);
    CHECK_EQ(n.ntcp, before);
    stop(e);
}

static void test_order_before_login(void) {
    Net n;
    Engine *e = start_acme(&n);
    ev_connect(e, 0);
    order(e, 0, 5, 'B', 100, 1, 0);
    CHECK_EQ(last_to(&n, 0).type, MSG_REJECT);
    CHECK_EQ(last_to(&n, 0).flags, REJ_NOT_LOGGED_IN);
    CHECK_EQ(last_to(&n, 0).id, 5);
    cancel(e, 0, 5, "ACME");
    CHECK_EQ(last_to(&n, 0).flags, REJ_NOT_LOGGED_IN);
    CHECK_EQ(n.closed[0], 0);              /* connection stays open */
    login(e, 0, "ana");
    CHECK_EQ(last_to(&n, 0).type, MSG_ACK);
    stop(e);
}

/* Account belongs to the name: position and cash survive a reconnect. */
static void test_account_survives_reconnect(void) {
    Net n;
    Engine *e = start_acme(&n);
    connect_login(e, 0, "ana");
    connect_login(e, 1, "ben");
    order(e, 0, 1, 'S', 10000, 5, 0);
    order(e, 1, 1, 'B', 10000, 5, 0);
    ev_disconnect(e, 1);
    connect_login(e, 7, "ben");            /* back, on another slot */
    CHECK_EQ(last_to(&n, 7).type, MSG_ACK);
    const Account *ben = engine_account(e, "ben");
    CHECK_EQ(ben->position[0], 5);
    CHECK_EQ(ben->cash[0], -50000);
    stop(e);
}

/* ---- Rule 2: client order ids ------------------------------------------ */

static void test_duplicate_ids(void) {
    const char *syms[] = {"ACME", "IBEX"};
    Net n;
    Engine *e = start(&n, syms, NULL, 2, 0, 0, false, NULL);
    connect_login(e, 0, "ana");
    connect_login(e, 1, "ben");
    order(e, 0, 1, 'B', 100, 1, 0);
    order_sym(e, 0, "IBEX", 1, 'B', 100, 1, 0); /* same id, other symbol */
    CHECK_EQ(last_to(&n, 0).flags, REJ_DUPLICATE_ID);
    order(e, 1, 1, 'B', 100, 1, 0);            /* other trader may use 1 */
    CHECK_EQ(last_to(&n, 1).type, MSG_ACK);
    cancel(e, 0, 1, "ACME");
    order(e, 0, 1, 'B', 100, 1, 0);            /* cancelled: id reusable */
    CHECK_EQ(last_to(&n, 0).type, MSG_ACK);
    order(e, 1, 2, 'S', 100, 2, 0);            /* fills ana's 1 and ben's own 1 */
    order(e, 0, 1, 'B', 100, 1, 0);            /* filled: id reusable again */
    CHECK_EQ(last_to(&n, 0).type, MSG_ACK);
    stop(e);
}

/* ---- Rule 3: replies to NEW_ORDER --------------------------------------- */

static void test_invalid_orders(void) {
    Net n;
    Engine *e = start_acme(&n);
    connect_login(e, 0, "ana");
    n.ntcp = 0;
    order(e, 0, 1, 'B', 100, 0, 0);
    order(e, 0, 2, 'B', 0, 1, 0);
    order(e, 0, 3, 'b', 100, 1, 0);
    order(e, 0, 4, 0, 100, 1, 0);
    order(e, 0, 5, 'B', 100, 1, 0x04);
    CHECK_EQ(count_to(&n, 0, MSG_REJECT), 5);
    for (int i = 0; i < n.ntcp; i++) {
        CHECK_EQ(n.tcp[i].msg.flags, REJ_INVALID);
    }
    CHECK_EQ(n.nudp, 0);                  /* rejected messages publish nothing */
    stop(e);
}

static void test_unknown_symbol(void) {
    Net n;
    Engine *e = start_acme(&n);
    connect_login(e, 0, "ana");
    order_sym(e, 0, "XYZ", 1, 'B', 100, 1, 0);
    CHECK_EQ(last_to(&n, 0).flags, REJ_UNKNOWN_SYMBOL);
    CHECK(strcmp(last_to(&n, 0).symbol, "XYZ") == 0);
    stop(e);
}

/* ACK first, then FILL; both sides get a FILL with their own id and side. */
static void test_ack_then_fills(void) {
    Net n;
    FILE *csv = tmpfile();
    Engine *e = start(&n, ACME_ONLY, NULL, 1, 0, 0, false, csv);
    connect_login(e, 0, "ana");
    connect_login(e, 1, "dana");
    n.ntcp = 0;
    order(e, 0, 11, 'S', 10001, 100, 0);
    order(e, 1, 22, 'B', 10003, 40, 0);
    char t[32];
    types_to(&n, 1, t, sizeof t);
    CHECK(strcmp(t, "AF") == 0);
    types_to(&n, 0, t, sizeof t);
    CHECK(strcmp(t, "AF") == 0);
    Message fb = last_to(&n, 1), fs = last_to(&n, 0);
    CHECK_EQ(fb.side, 'B'); CHECK_EQ(fb.id, 22); CHECK_EQ(fb.qty, 40);
    CHECK_EQ(fb.price, 10001); CHECK_EQ(fb.qty2, 0);
    CHECK_EQ(fs.side, 'S'); CHECK_EQ(fs.id, 11); CHECK_EQ(fs.qty2, 60);
    CHECK(strcmp(fs.symbol, "ACME") == 0);

    /* C5: one CSV line per trade. */
    rewind(csv);
    char line[256], last[256] = "";
    int lines = 0;
    while (fgets(line, sizeof line, csv)) {
        lines++;
        snprintf(last, sizeof last, "%s", line);
    }
    CHECK_EQ(lines, 2);
    long long id, ms;
    char sym[16], px[16], buyer[16], seller[16], ag;
    unsigned qty;
    int got = sscanf(last, "%lld,%lld,%15[^,],%15[^,],%u,%15[^,],%15[^,],%c",
                     &id, &ms, sym, px, &qty, buyer, seller, &ag);
    CHECK_EQ(got, 8);
    CHECK_EQ(id, 1);
    CHECK(ms > 1700000000000LL);          /* a real wall-clock time */
    CHECK(strcmp(px, "100.01") == 0);
    CHECK_EQ(qty, 40);
    CHECK(strcmp(buyer, "dana") == 0);
    CHECK(strcmp(seller, "ana") == 0);
    CHECK_EQ(ag, 'B');
    stop(e);
    fclose(csv);
}

/* IOC: ACK, FILL(s), CANCELLED for the rest; and ACK + CANCELLED when nothing fills. */
static void test_ioc_replies(void) {
    Net n;
    Engine *e = start_acme(&n);
    connect_login(e, 0, "ana");
    connect_login(e, 1, "ben");
    order(e, 0, 1, 'S', 100, 3, 0);
    n.ntcp = 0;
    order(e, 1, 9, 'B', 100, 10, ORDER_IOC);
    char t[32];
    types_to(&n, 1, t, sizeof t);
    CHECK(strcmp(t, "AFX") == 0);
    CHECK_EQ(last_to(&n, 1).qty, 7);
    n.ntcp = 0;
    order(e, 1, 10, 'B', 100, 5, ORDER_IOC); /* book is empty now */
    types_to(&n, 1, t, sizeof t);
    CHECK(strcmp(t, "AX") == 0);            /* never a REJECT */
    CHECK_EQ(last_to(&n, 1).qty, 5);
    CHECK_EQ(last_to(&n, 1).id, 10);
    order(e, 1, 10, 'B', 100, 5, 0);        /* IOC id is free again */
    CHECK_EQ(last_to(&n, 1).type, MSG_ACK);
    stop(e);
}

/* ---- Rule 4: CANCEL ------------------------------------------------------- */

static void test_cancel_by_id_only(void) {
    Net n;
    Engine *e = start_acme(&n);
    connect_login(e, 0, "ana");
    connect_login(e, 1, "ben");
    order(e, 0, 5, 'B', 100, 10, 0);
    order(e, 1, 1, 'S', 100, 4, 0);
    cancel(e, 1, 5, "ACME");                /* ben cannot cancel ana's id 5 */
    CHECK_EQ(last_to(&n, 1).flags, REJ_NOT_FOUND);
    cancel(e, 0, 5, "WRONG");               /* symbol field is not checked */
    Message x = last_to(&n, 0);
    CHECK_EQ(x.type, MSG_CANCELLED);
    CHECK_EQ(x.qty, 6);                     /* what was still open */
    CHECK(strcmp(x.symbol, "ACME") == 0);
    cancel(e, 0, 5, "ACME");
    CHECK_EQ(last_to(&n, 0).flags, REJ_NOT_FOUND);
    stop(e);
}

/* ---- Rule 5: cancel-on-disconnect ---------------------------------------- */

static void test_cancel_on_disconnect(void) {
    Net n;
    Engine *e = start_acme(&n);
    connect_login(e, 0, "ana");
    connect_login(e, 1, "ben");
    subscribe(e, 5000);
    order(e, 0, 1, 'S', 10000, 5, 0);
    order(e, 0, 2, 'S', 10100, 5, 0);
    n.ntcp = 0;
    n.nudp = 0;
    ev_disconnect(e, 0);
    CHECK_EQ(n.ntcp, 0);                    /* nothing sent to the trader, who is gone */
    char u[16];
    udp_types(&n, 5000, u, sizeof u);
    CHECK(strcmp(u, "Q") == 0);             /* one QUOTE for the symbol that lost orders */
    CHECK_EQ(n.udp[0].msg.qty2, 0);         /* ask side now empty */
    order(e, 1, 1, 'B', 20000, 10, 0);
    CHECK_EQ(count_to(&n, 1, MSG_FILL), 0);
    stop(e);
}

/* ---- Rule 6: market data -------------------------------------------------- */

static void test_market_data_sequence(void) {
    const char *syms[] = {"ACME", "IBEX"};
    Net n;
    Engine *e = start(&n, syms, NULL, 2, 0, 0, false, NULL);
    connect_login(e, 0, "ana");
    connect_login(e, 1, "ben");
    subscribe(e, 5000);                    /* snapshot: 2 QUOTEs */
    char u[64];
    udp_types(&n, 5000, u, sizeof u);
    CHECK(strcmp(u, "QQ") == 0);
    subscribe(e, 5000);                    /* same address again: ignored */
    CHECK_EQ(n.nudp, 2);
    order(e, 0, 1, 'S', 10001, 100, 0);    /* accepted, no trade: Q */
    order(e, 0, 2, 'S', 10001, 50, 0);     /* top unchanged: still a Q */
    order(e, 1, 1, 'B', 10001, 120, 0);    /* two trades then a Q */
    cancel(e, 0, 2, "ACME");               /* successful cancel: Q */
    cancel(e, 0, 99, "ACME");              /* rejected: nothing */
    order(e, 1, 2, 'B', 0, 1, 0);          /* rejected: nothing */
    subscribe(e, 6000);                    /* newcomer: snapshot to BOTH */
    udp_types(&n, 5000, u, sizeof u);
    CHECK(strcmp(u, "QQQQTTQQQQ") == 0);
    udp_types(&n, 6000, u, sizeof u);
    CHECK(strcmp(u, "QQ") == 0);

    /* Sequence numbers 1, 2, 3, ... with no gaps, over all symbols together. */
    uint32_t expect = 1;
    int ok = 1;
    for (int i = 0; i < n.nudp; i++) {
        if (n.udp[i].conn == 5000 && n.udp[i].msg.id != expect++) ok = 0;
    }
    CHECK(ok);
    /* The two snapshot QUOTEs go to both with the same seq numbers. */
    CHECK_EQ(n.udp[n.nudp - 1].msg.id, n.udp[n.nudp - 2].msg.id);

    /* TRADE: side = aggressor, qty, price. */
    Message t1 = n.udp[4].msg;
    CHECK_EQ(t1.type, MSG_TRADE);
    CHECK_EQ(t1.side, 'B');
    CHECK_EQ(t1.qty, 100);
    CHECK_EQ(t1.price, 10001);
    /* QUOTE after the trade: bid empty (0/0), ask 30 @ 100.01. */
    Message q = n.udp[6].msg;
    CHECK_EQ(q.qty, 0); CHECK_EQ(q.price, 0);
    CHECK_EQ(q.qty2, 30); CHECK_EQ(q.price2, 10001);
    stop(e);
}

/* ---- S3: risk checks ----------------------------------------------------- */

static void test_risk_limits(void) {
    Net n;
    Engine *e = start(&n, ACME_ONLY, NULL, 1, 100, 150, false, NULL);
    connect_login(e, 0, "ana");
    connect_login(e, 1, "ben");
    order(e, 0, 1, 'B', 100, 101, 0);       /* above per-order max */
    CHECK_EQ(last_to(&n, 0).flags, REJ_RISK_LIMIT);
    order(e, 0, 2, 'B', 100, 100, 0);       /* ok: 0 + 0 + 100 <= 150 */
    CHECK_EQ(last_to(&n, 0).type, MSG_ACK);
    order(e, 0, 3, 'B', 100, 51, 0);        /* 0 + 100 open + 51 > 150 */
    CHECK_EQ(last_to(&n, 0).flags, REJ_RISK_LIMIT);
    order(e, 0, 4, 'B', 100, 50, 0);        /* exactly 150: allowed */
    CHECK_EQ(last_to(&n, 0).type, MSG_ACK);
    order(e, 1, 1, 'S', 100, 100, 0);       /* ana now long 100, open buy 50 */
    order(e, 0, 5, 'S', 105, 100, 0);       /* sell side: -100 + 0 + 100 = 0 ok (105: above her bid, inside the band) */
    CHECK_EQ(last_to(&n, 0).type, MSG_ACK);
    stop(e);
}

static void test_price_band(void) {
    const char *syms[] = {"ACME", "NOREF"};
    const Price refs[] = {10000, 0};
    Net n;
    Engine *e = start(&n, syms, refs, 2, 0, 0, false, NULL);
    connect_login(e, 0, "ana");
    connect_login(e, 1, "ben");
    order(e, 0, 1, 'B', 11001, 1, 0);       /* 10.01 % above reference */
    CHECK_EQ(last_to(&n, 0).flags, REJ_PRICE_BAND);
    order(e, 0, 2, 'B', 11000, 1, 0);       /* exactly 10 %: allowed */
    CHECK_EQ(last_to(&n, 0).type, MSG_ACK);
    cancel(e, 0, 2, "ACME");                /* remove it so it does not trade below */
    order(e, 0, 3, 'B', 8999, 1, 0);
    CHECK_EQ(last_to(&n, 0).flags, REJ_PRICE_BAND);
    order_sym(e, 0, "NOREF", 4, 'B', 1, 1, 0); /* no reference, no trade: no band */
    CHECK_EQ(last_to(&n, 0).type, MSG_ACK);
    order(e, 1, 1, 'S', 10500, 1, 0);       /* ben sells; then trade at 105 */
    order(e, 0, 5, 'B', 10500, 1, 0);
    order(e, 0, 6, 'S', 11550, 1, 0);       /* band now around 105.00: 115.50 ok */
    CHECK_EQ(last_to(&n, 0).type, MSG_ACK);
    order(e, 0, 7, 'S', 11551, 1, 0);
    CHECK_EQ(last_to(&n, 0).flags, REJ_PRICE_BAND);
    stop(e);
}

/* ---- S4: end of day -------------------------------------------------------- */

/* Handout example: dana buys 180 for -18002.40, last 100.03 -> pnl 3.00. */
static void test_eod_handout_example(void) {
    Net n;
    Engine *e = start_acme(&n);
    connect_login(e, 0, "ana");
    connect_login(e, 1, "ben");
    connect_login(e, 2, "cris");
    connect_login(e, 3, "dana");
    order(e, 0, 1, 'S', 10001, 100, 0);
    order(e, 1, 1, 'S', 10001, 50, 0);
    order(e, 2, 1, 'S', 10003, 200, 0);
    order(e, 3, 1, 'B', 10003, 180, 0);
    FILE *f = tmpfile();
    engine_write_eod(e, f);
    rewind(f);
    char line[128];
    fgets(line, sizeof line, f);
    CHECK(strcmp(line, "trader,symbol,position,cash,mark,pnl\n") == 0);
    int found = 0;
    while (fgets(line, sizeof line, f)) {
        if (strcmp(line, "dana,ACME,180,-18002.40,100.03,3.00\n") == 0) found++;
        if (strncmp(line, "ana,ACME,-100,10001.00,100.03,", 30) == 0) found++;
    }
    CHECK_EQ(found, 2);
    fclose(f);

    f = tmpfile();
    engine_print_summary(e, f);
    rewind(f);
    char all[512] = "";
    size_t got = fread(all, 1, sizeof all - 1, f);
    all[got] = '\0';
    CHECK(strstr(all, "ACME") != NULL);
    CHECK(strstr(all, "180") != NULL);     /* volume */
    CHECK(strstr(all, "100.01") != NULL);  /* low */
    fclose(f);
    stop(e);
}

/* Big numbers: cash must not overflow 32 bits. */
static void test_cash_64bit(void) {
    Net n;
    Engine *e = start_acme(&n);
    connect_login(e, 0, "ana");
    connect_login(e, 1, "ben");
    order(e, 0, 1, 'S', 4000000000u, 1000000, 0); /* $40M x 1M shares */
    order(e, 1, 1, 'B', 4000000000u, 1000000, 0);
    const Account *ben = engine_account(e, "ben");
    CHECK(ben->cash[0] == -4000000000000000LL);
    stop(e);
}

/* ---- X6 ------------------------------------------------------------------- */

static void test_self_trade_prevention(void) {
    Net n;
    Engine *e = start(&n, ACME_ONLY, NULL, 1, 0, 0, true, NULL);
    connect_login(e, 0, "ana");
    order(e, 0, 1, 'S', 100, 5, 0);
    n.ntcp = 0;
    order(e, 0, 2, 'B', 100, 5, 0);
    char t[16];
    types_to(&n, 0, t, sizeof t);
    CHECK(strcmp(t, "AX") == 0);          /* no FILL, incoming cancelled */
    CHECK_EQ(last_to(&n, 0).id, 2);
    cancel(e, 0, 1, "ACME");               /* the resting one is still there */
    CHECK_EQ(last_to(&n, 0).type, MSG_CANCELLED);
    stop(e);
}

/* Unknown and server-only message types are refused, not crashed on. */
static void test_bad_types(void) {
    Net n;
    Engine *e = start_acme(&n);
    connect_login(e, 0, "ana");
    Event ev = {.type = EV_MESSAGE, .conn = 0, .bad_type = true};
    ev.msg.type = 'Z';
    engine_handle(e, &ev);
    CHECK_EQ(last_to(&n, 0).flags, REJ_INVALID);
    Message f = {0};
    f.type = MSG_FILL;
    ev_msg(e, 0, f);
    CHECK_EQ(last_to(&n, 0).flags, REJ_INVALID);
    CHECK_EQ(n.closed[0], 0);
    stop(e);
}

/* Many live orders: the dynamic array grows; ASan checks the realloc. */
static void test_many_live_orders(void) {
    Net n;
    Engine *e = start_acme(&n);
    connect_login(e, 0, "ana");
    for (uint32_t i = 1; i <= 300; i++) {
        order(e, 0, i, 'B', 100 + i % 50, 1, 0);
    }
    CHECK_EQ(engine_account(e, "ana")->nlive, 300);
    for (uint32_t i = 1; i <= 300; i += 2) {
        cancel(e, 0, i, "ACME");
    }
    CHECK_EQ(engine_account(e, "ana")->nlive, 150);
    ev_disconnect(e, 0);
    CHECK_EQ(engine_account(e, "ana")->nlive, 0);
    CHECK_EQ(book_count(&e->syms[0].book, SIDE_BUY), 0);
    stop(e);
}

int main(void) {
    RUN(test_login_ok_and_ack);
    RUN(test_login_rejections_close);
    RUN(test_order_before_login);
    RUN(test_account_survives_reconnect);
    RUN(test_duplicate_ids);
    RUN(test_invalid_orders);
    RUN(test_unknown_symbol);
    RUN(test_ack_then_fills);
    RUN(test_ioc_replies);
    RUN(test_cancel_by_id_only);
    RUN(test_cancel_on_disconnect);
    RUN(test_market_data_sequence);
    RUN(test_risk_limits);
    RUN(test_price_band);
    RUN(test_eod_handout_example);
    RUN(test_cash_64bit);
    RUN(test_self_trade_prevention);
    RUN(test_bad_types);
    RUN(test_many_live_orders);
    return TEST_SUMMARY();
}
