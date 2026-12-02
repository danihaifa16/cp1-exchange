/*
 * engine.h - the exchange logic, independent of threads and sockets.
 *
 * Exactly one thread (the engine thread) calls engine_handle(). It owns
 * every book, every account and the subscriber list, so none of them
 * needs a lock. Replies leave through the callbacks in EngineIO, which
 * lets the tests run the engine with a fake network.
 */
#ifndef CP1_ENGINE_H
#define CP1_ENGINE_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "exchange/book.h"
#include "exchange/common.h"
#include "exchange/net.h"
#include "exchange/protocol.h"
#include "exchange/udp.h"
#include "symbols.h"

#define MAX_CLIENTS 64      /* simultaneous connections (handout: at least 8) */
#define MAX_TRADERS 256     /* accounts ever created (they persist across logins) */
#define MAX_SUBSCRIBERS 64  /* UDP market-data subscribers */

/* What happened, produced by the other threads, consumed by the engine. */
typedef enum {
    EV_CONNECT,    /* accept loop: new connection in slot `conn` */
    EV_MESSAGE,    /* client thread: `msg` arrived on `conn` */
    EV_DISCONNECT, /* client thread: `conn` closed */
    EV_SUBSCRIBE   /* market-data thread: SUBSCRIBE datagram from `from` */
} EventType;

typedef struct {
    EventType type;
    uint32_t conn;
    bool bad_type; /* EV_MESSAGE: unknown type letter */
    Message msg;
    NetAddr from;  /* EV_SUBSCRIBE */
} Event;

/* How the engine talks to the outside world. */
typedef struct {
    void (*send)(uint32_t conn, const Message *msg, void *ctx);     /* TCP reply */
    void (*close_conn)(uint32_t conn, void *ctx);                    /* drop a connection */
    void (*publish)(const NetAddr *to, const Message *msg, void *ctx); /* UDP datagram */
    void *ctx;
} EngineIO;

/* Start-up settings (from the command line). */
typedef struct {
    SymbolSpec symbols[MAX_SYMBOLS];
    int nsymbols;
    Qty max_order_qty;  /* S3: 0 = no limit */
    int64_t max_pos;    /* S3: per trader and symbol, 0 = no limit */
    bool self_trade_prevention; /* X6 */
} EngineConfig;

/* One live (resting or being processed) order of a trader. */
typedef struct {
    ClientOrderId client_id; /* the bot's id */
    OrderId oid;             /* our internal id */
    int sym;                 /* index into Engine.syms */
    Side side;
    Price price;             /* limit price (for self-trade prevention) */
    Qty open;                /* quantity still open */
} LiveOrder;

typedef struct {
    char name[NAME_LEN + 1];
    int conn;                       /* connection slot, -1 if not connected */
    int64_t position[MAX_SYMBOLS];  /* shares, negative = short */
    int64_t cash[MAX_SYMBOLS];      /* ticks received minus ticks paid */
    bool traded[MAX_SYMBOLS];       /* has a row in eod.csv */
    LiveOrder *live;                /* dynamic array, owned by the engine */
    size_t nlive, cap;
} Account;

typedef struct {
    SymbolSpec spec;
    OrderBook *book;      /* owned: book_create in engine_init, book_destroy in engine_destroy */
    Price last;           /* last trade price, 0 before the first trade */
    Price high, low;
    uint64_t volume;      /* shares traded */
    uint64_t ntrades;
} SymbolState;

typedef struct {
    bool open;    /* slot in use */
    int trader;   /* account index after LOGIN, -1 before */
    bool closing; /* we rejected the LOGIN and asked to close: ignore the rest */
} ConnState;

typedef struct {
    EngineConfig cfg;
    EngineIO io;
    SymbolState syms[MAX_SYMBOLS];
    int nsyms;
    Account accounts[MAX_TRADERS];
    int naccounts;
    ConnState conns[MAX_CLIENTS];
    NetAddr subs[MAX_SUBSCRIBERS];
    int nsubs;
    uint32_t md_seq;     /* last market-data sequence number sent */
    uint64_t trade_id;   /* last trade id written */
    OrderId next_oid;    /* internal order ids */
    FILE *trades;        /* trades.csv, may be NULL */
    FILE *log;           /* human-readable log, may be NULL */
    /* The ACK of the order being processed is sent just before its first
     * FILL (or right after matching), so the ACK always comes first. */
    bool ack_pending;
    uint32_t ack_conn;
    Message ack_msg;
} Engine;

/* Set up. Writes the trades.csv header if `trades` is not NULL.
 * Returns 0, or -1 if a book could not be allocated (nothing to free). */
int engine_init(Engine *e, const EngineConfig *cfg, const EngineIO *io, FILE *trades, FILE *log);

/* Free everything the engine owns (books, live-order arrays). */
void engine_destroy(Engine *e);

/* Process one event. */
void engine_handle(Engine *e, const Event *ev);

/* S4: per-symbol summary (volume, trades, last, high/low) as text. */
void engine_print_summary(const Engine *e, FILE *out);

/* S4: eod.csv: trader,symbol,position,cash,mark,pnl */
void engine_write_eod(const Engine *e, FILE *out);

/* Lookups, used by tests. NULL / -1 if not found. */
const Account *engine_account(const Engine *e, const char *name);
int engine_symbol_index(const Engine *e, const char *symbol);

#endif /* CP1_ENGINE_H */
