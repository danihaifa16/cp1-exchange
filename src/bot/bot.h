/*
 * bot.h - the bot core: order tracking, accounting, market data.
 *
 * Accounting is done HERE, from FILL messages only, never in a strategy
 * (handout pitfall: "Cash updated in the strategy instead of the bot core").
 * The core does not own the socket: it sends through a function pointer,
 * so the tests can run it without a network.
 */
#ifndef CP1_BOT_H
#define CP1_BOT_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "exchange/common.h"
#include "exchange/protocol.h"

#define BOT_MAX_SYMBOLS 16
#define BOT_MAX_ORDERS 256

/* What the bot knows about one symbol. */
typedef struct {
    char name[SYMBOL_LEN + 1];
    int64_t position;  /* shares, negative = short */
    int64_t cash;      /* ticks: + for sales, - for purchases */
    Price last;        /* last TRADE price seen on the feed, 0 = none */
    Price bid, ask;    /* last QUOTE, 0 = empty side */
    Qty bid_qty, ask_qty;
} BotSymbol;

/* One of our orders that is not finished yet. */
typedef struct {
    ClientOrderId id;
    int sym;
    Side side;
    Price price;
    Qty open;
    bool acked;
    bool cancel_sent; /* CANCEL already sent: don't send it again */
} BotOrder;

/* Strategy parameters (all from the command line). */
typedef struct {
    long interval_ms;    /* how often on_timer runs */
    Qty qty;             /* order size */
    int64_t max_pos;     /* never go beyond +/- this many shares */
    Price spread;        /* market maker: half-spread in ticks */
    Price skew;          /* market maker: ticks of price shift per `qty` shares held */
    Price requote;       /* market maker: replace a quote only if its price is off by >= this */
    Price price;         /* starting/fallback price */
    long count;          /* buy/sell strategies: how many orders */
    unsigned seed;       /* random numbers */
    long backoff_ms;     /* market maker: first pause after a RISK_LIMIT / PRICE_BAND reject */
    uint64_t max_traded; /* stop placing orders once this many shares traded (0 = no cap) */
} BotParams;

typedef struct Bot Bot;

/* A strategy is a table of callbacks (function pointers). NULL = not used. */
typedef struct {
    const char *name;
    void (*on_timer)(Bot *bot);                      /* every interval_ms */
    void (*on_quote)(Bot *bot, int sym);             /* after a QUOTE */
    void (*on_fill)(Bot *bot, int sym, const Message *fill);
    /* A NEW_ORDER was refused: `side` of that order, `reason` = RejectReason.
     * Lets the strategy adapt at run time to limits it was never told. */
    void (*on_reject)(Bot *bot, Side side, uint8_t reason);
} Strategy;

/* How the core sends a message: returns 1 on success, -1 on failure. */
typedef int (*BotSendFn)(const Message *msg, void *ctx);

struct Bot {
    char name[NAME_LEN + 1];
    char symbol[SYMBOL_LEN + 1]; /* the symbol the strategy trades */
    BotParams p;
    const Strategy *strategy;
    BotSendFn send;
    void *send_ctx;
    bool verbose;

    BotSymbol syms[BOT_MAX_SYMBOLS];
    int nsyms;
    BotOrder orders[BOT_MAX_ORDERS];
    int norders;
    ClientOrderId next_id;   /* only goes up: ids are never reused */

    uint32_t md_seq;         /* last market-data sequence number */
    uint64_t md_msgs;        /* datagrams received */
    uint64_t md_gaps;        /* messages missed (S1 gap detection) */
    uint64_t md_stale;       /* duplicates / out of order, ignored */
    uint64_t fills, rejects;
    uint64_t rejects_by_reason[8]; /* index = RejectReason (REJ_INVALID .. REJ_PRICE_BAND) */
    uint64_t traded;         /* shares bought + sold, for --max-traded */
    FILE *ledger;            /* our own trade ledger (one line per FILL), or NULL */
    uint64_t ledger_rows;
    int64_t paused_until[2]; /* market maker: [0] buy side, [1] sell side, monotonic ms */
    long backoff[2];         /* market maker: current pause length per side, ms */
    bool sent_count_done;    /* buy/sell strategies: finished placing */
    long placed;             /* orders placed so far */
};

/* Set up a bot. `strategy` may be NULL (manual use, tests). */
void bot_init(Bot *b, const char *name, const char *symbol, const BotParams *p,
              const Strategy *strategy, BotSendFn send, void *send_ctx);

/* Index of a symbol's state, created on first use; -1 if the table is full. */
int bot_sym(Bot *b, const char *symbol);

/* Place an order on the bot's symbol. Returns the client id, or 0 if it was
 * not sent (qty or price 0, too many open orders, or the send failed). */
ClientOrderId bot_buy(Bot *b, Qty qty, Price price, uint8_t flags);
ClientOrderId bot_sell(Bot *b, Qty qty, Price price, uint8_t flags);

/* Ask to cancel one of our orders. Returns 1 if the CANCEL was sent. */
int bot_cancel(Bot *b, ClientOrderId id);

/* Cancel every open order (used before exiting). Returns how many. */
int bot_cancel_all(Bot *b);

/* Handle one TCP message from the exchange (ACK, REJECT, FILL, CANCELLED). */
void bot_on_message(Bot *b, const Message *m);

/* Handle one market-data datagram (TRADE, QUOTE): gap detection + state. */
void bot_on_market_data(Bot *b, const Message *m);

/* Our open order on one side, or NULL. */
BotOrder *bot_find_side(Bot *b, int sym, Side side);

/* Open quantity on one side of a symbol (for position limits). */
int64_t bot_open_qty(const Bot *b, int sym, Side side);

/* Mid price: (bid+ask)/2 if both, else last trade, else the one side, else 0. */
Price bot_mid(const Bot *b, int sym);

/* Mark price for P&L: last trade, else mid, else 0. */
Price bot_mark(const Bot *b, int sym);

/* cash + position * mark, in ticks. */
int64_t bot_pnl(const Bot *b, int sym);

/* Write our trade ledger to `f` (opened by the caller, who also closes it):
 * a header now, then one flushed line per FILL, like the exchange's
 * trades.csv. Returns 0, or -1 if the header could not be written. */
int bot_set_ledger(Bot *b, FILE *f);

/* Final report: position, cash and P&L per symbol traded. */
void bot_report(const Bot *b, FILE *out);

/* Strategies (strategies.c). NULL if the name is unknown. */
const Strategy *strategy_by_name(const char *name);

#endif /* CP1_BOT_H */
