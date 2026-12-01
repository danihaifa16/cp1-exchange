/*
 * engine.h - the exchange logic, independent of threads and sockets.
 *
 * The engine receives Events one at a time (from the queue, in the real
 * exchange) and answers by calling a send function. Only one thread may
 * call engine_handle, which is why the books need no locks.
 */
#ifndef CP1_ENGINE_H
#define CP1_ENGINE_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "book.h"
#include "protocol.h"

#define MAX_SYMBOLS 16
#define MAX_CLIENTS 64

/* What happened. Produced by reader threads, the accept loop and the
 * market-data thread; consumed by the engine. */
typedef enum {
    EV_CONNECT,    /* a new client got slot `conn` */
    EV_MESSAGE,    /* client `conn` sent `msg` */
    EV_DISCONNECT, /* client `conn` closed its connection */
    EV_TICK        /* market-data timer: publish best bid/ask */
} EventType;

typedef struct {
    EventType type;
    uint32_t conn;   /* client slot (0 .. MAX_CLIENTS-1); unused for EV_TICK */
    bool bad_type;   /* EV_MESSAGE only: msg_decode said the type is unknown */
    Message msg;     /* EV_MESSAGE only */
} Event;

/* How the engine sends a message to client `conn`. */
typedef void (*SendFn)(uint32_t conn, const Message *msg, void *ctx);

typedef struct {
    Price bid, ask; /* last published best bid/ask (0 = none) */
    Qty bid_qty, ask_qty;
} Snapshot;

typedef struct {
    Book books[MAX_SYMBOLS];
    Snapshot published[MAX_SYMBOLS]; /* what clients last saw per book */
    int nbooks;
    bool connected[MAX_CLIENTS];
    SendFn send;
    void *send_ctx;
    FILE *trades;        /* trades.csv (may be NULL) */
    FILE *log;           /* human-readable log (may be NULL) */
    uint64_t trade_seq;  /* number of trades so far */
    /* Set while handling one NEW_ORDER: the ACK has not been sent yet.
     * The first fill sends it, so a client always sees ACK before FILL. */
    bool ack_pending;
    uint32_t ack_conn;
    Message ack_msg;
} Engine;

/* Start an engine. Writes the CSV header if `trades` is not NULL. */
void engine_init(Engine *e, SendFn send, void *send_ctx, FILE *trades, FILE *log);

/* Free all books (resting orders). Does not close the FILEs. */
void engine_destroy(Engine *e);

/* Process one event. */
void engine_handle(Engine *e, const Event *ev);

/* The book for `symbol`, or NULL if no order for it was ever accepted. */
Book *engine_find_book(Engine *e, const char *symbol);

#endif /* CP1_ENGINE_H */
