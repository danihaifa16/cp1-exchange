/*
 * bot_main.c - a trading bot that connects to the exchange.
 *
 *   main thread    sends orders (and sometimes cancels)
 *   reader thread  prints replies, tracks position/cash and open orders
 *
 * Usage: ./bot [-H host] [-p port] [-s symbol] [-m buy|sell|random]
 *              [-n count] [-P price] [-q qty] [-i interval_ms] [-l linger_s]
 *   -n 0 (default for random) = keep trading until Ctrl-C
 *   -l N  = disconnect N seconds after the last order (default: stay until Ctrl-C)
 * Prices are in cents: -P 10000 means 100.00.
 */
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "net.h"
#include "protocol.h"

#define MAX_OPEN 256

static atomic_int g_stop = 0;

/* Settings from the command line. */
typedef enum { MODE_BUY, MODE_SELL, MODE_RANDOM } Mode;

typedef struct {
    const char *host;
    uint16_t port;
    char symbol[SYMBOL_LEN + 1];
    Mode mode;
    long count;     /* orders to send; 0 = unlimited */
    Price price;
    Qty qty;
    long interval_ms;
    long linger_s;  /* -1 = stay until Ctrl-C */
} Config;

/* State shared by the two threads (protected by `lock`). */
typedef struct {
    pthread_mutex_t lock;
    int fd;
    long long position;      /* shares held: + after buys, - after sells */
    long long cash;          /* cents: - when buying, + when selling */
    long fills;
    OrderId open[MAX_OPEN];  /* ids that were ACKed and are not done yet */
    int nopen;
    Price bid, ask;          /* last market data (0 = none) */
} Bot;

/* Ctrl-C: just set the flag. */
static void on_signal(int sig) {
    (void)sig;
    atomic_store(&g_stop, 1);
}

/* Sleep `ms` milliseconds in small steps, stopping early on Ctrl-C. */
static void nap(long ms) {
    while (ms > 0 && !atomic_load(&g_stop)) {
        long step = ms < 50 ? ms : 50;
        struct timespec ts = {0, step * 1000000L};
        nanosleep(&ts, NULL);
        ms -= step;
    }
}

/* Remove an id from the open list (swap with the last one). Lock held. */
static void forget_open(Bot *b, OrderId id) {
    for (int i = 0; i < b->nopen; i++) {
        if (b->open[i] == id) {
            b->open[i] = b->open[--b->nopen];
            return;
        }
    }
}

/* Print a price in cents as 100.50. */
static void print_price(Price p) {
    printf("%u.%02u", p / 100, p % 100);
}

/* Reader thread: print each message and update the shared state. */
static void *reader_thread(void *arg) {
    Bot *b = arg;
    Message m;
    while (recv_msg(b->fd, &m) == 1) {
        pthread_mutex_lock(&b->lock);
        switch (m.type) {
        case MSG_ACK:
            if (b->nopen < MAX_OPEN) {
                b->open[b->nopen++] = m.order_id;
            }
            printf("ACK      id=%llu\n", (unsigned long long)m.order_id);
            break;
        case MSG_FILL: {
            long long signed_qty = (m.side == SIDE_BUY) ? (long long)m.qty : -(long long)m.qty;
            b->position += signed_qty;
            b->cash -= signed_qty * (long long)m.price;
            b->fills++;
            if (m.aux == 0) {
                forget_open(b, m.order_id); /* nothing left open */
            }
            printf("FILL     id=%llu %s %u @ ", (unsigned long long)m.order_id,
                   m.side == SIDE_BUY ? "BOUGHT" : "SOLD", m.qty);
            print_price(m.price);
            printf("  (open %u)  position=%lld cash=%.2f\n", m.aux, b->position,
                   (double)b->cash / 100.0);
            break;
        }
        case MSG_CANCELED:
            forget_open(b, m.order_id);
            printf("CANCELED id=%llu qty=%u\n", (unsigned long long)m.order_id, m.qty);
            break;
        case MSG_REJECT:
            printf("REJECT   id=%llu reason=%u\n", (unsigned long long)m.order_id, m.reason);
            break;
        case MSG_BOOK:
            b->bid = m.price;
            b->ask = m.aux;
            printf("BOOK     %s bid ", m.symbol);
            print_price(m.price);
            printf(" x %u | ask ", m.qty);
            print_price(m.aux);
            printf(" x %llu\n", (unsigned long long)m.order_id);
            break;
        default:
            printf("?        type=%u\n", m.type);
        }
        fflush(stdout);
        pthread_mutex_unlock(&b->lock);
    }
    if (!atomic_load(&g_stop)) {
        printf("exchange closed the connection\n");
        atomic_store(&g_stop, 1); /* tell main to stop too */
    }
    return NULL;
}

/* Send one NEW_ORDER. */
static int send_order(Bot *b, const Config *cfg, OrderId id, Side side,
                      Price price, Qty qty, uint8_t flags) {
    Message m = {0};
    m.type = MSG_NEW_ORDER;
    m.side = (uint8_t)side;
    m.flags = flags;
    memcpy(m.symbol, cfg->symbol, sizeof m.symbol);
    m.order_id = id;
    m.price = price;
    m.qty = qty;
    printf("SEND     id=%llu %s %u @ ", (unsigned long long)id,
           side == SIDE_BUY ? "BUY" : "SELL", qty);
    print_price(price);
    printf("%s\n", flags & ORDER_IOC ? " IOC" : "");
    fflush(stdout);
    return send_msg(b->fd, &m);
}

/* Send one CANCEL. */
static int send_cancel(Bot *b, const Config *cfg, OrderId id) {
    Message m = {0};
    m.type = MSG_CANCEL;
    memcpy(m.symbol, cfg->symbol, sizeof m.symbol);
    m.order_id = id;
    printf("SEND     cancel id=%llu\n", (unsigned long long)id);
    fflush(stdout);
    return send_msg(b->fd, &m);
}

/* Random mode: decide the next action from the last market data. */
static int random_step(Bot *b, const Config *cfg, OrderId id) {
    pthread_mutex_lock(&b->lock);
    Price bid = b->bid, ask = b->ask;
    OrderId oldest = b->nopen > 0 ? b->open[0] : 0;
    int nopen = b->nopen;
    pthread_mutex_unlock(&b->lock);

    if (nopen > 5 && rand() % 3 == 0) {
        return send_cancel(b, cfg, oldest); /* tidy up old orders */
    }
    /* Mid price: average of bid and ask if both exist, else our base price. */
    Price mid = (bid && ask) ? (bid + ask) / 2 : (bid ? bid : (ask ? ask : cfg->price));
    Side side = rand() % 2 ? SIDE_BUY : SIDE_SELL;
    int offset = rand() % 101 - 50;            /* -0.50 .. +0.50 around mid */
    long p = (long)mid + offset;
    Price price = p < 1 ? 1 : (Price)p;
    Qty qty = 1 + (Qty)(rand() % (int)cfg->qty);
    uint8_t flags = (rand() % 5 == 0) ? ORDER_IOC : 0;
    return send_order(b, cfg, id, side, price, qty, flags);
}

/* Print usage and exit. */
static void usage(const char *prog) {
    fprintf(stderr,
            "usage: %s [-H host] [-p port] [-s symbol] [-m buy|sell|random]\n"
            "          [-n count] [-P price_cents] [-q qty] [-i interval_ms] [-l linger_s]\n",
            prog);
    exit(2);
}

/* Read the command line into a Config. */
static Config parse_args(int argc, char **argv) {
    Config c = {"localhost", 9000, "AAPL", MODE_RANDOM, 0, 10000, 10, 500, -1};
    bool count_given = false;
    int opt;
    while ((opt = getopt(argc, argv, "H:p:s:m:n:P:q:i:l:")) != -1) {
        switch (opt) {
        case 'H': c.host = optarg; break;
        case 'p': c.port = (uint16_t)atoi(optarg); break;
        case 's': snprintf(c.symbol, sizeof c.symbol, "%s", optarg); break;
        case 'm':
            if (strcmp(optarg, "buy") == 0) c.mode = MODE_BUY;
            else if (strcmp(optarg, "sell") == 0) c.mode = MODE_SELL;
            else if (strcmp(optarg, "random") == 0) c.mode = MODE_RANDOM;
            else usage(argv[0]);
            break;
        case 'n': c.count = atol(optarg); count_given = true; break;
        case 'P': c.price = (Price)atol(optarg); break;
        case 'q': c.qty = (Qty)atol(optarg); break;
        case 'i': c.interval_ms = atol(optarg); break;
        case 'l': c.linger_s = atol(optarg); break;
        default: usage(argv[0]);
        }
    }
    if (!count_given && c.mode != MODE_RANDOM) {
        c.count = 1; /* buy/sell: one order unless told otherwise */
    }
    if (c.qty == 0) {
        c.qty = 1;
    }
    return c;
}

int main(int argc, char **argv) {
    Config cfg = parse_args(argc, argv);

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
    srand((unsigned)time(NULL) ^ (unsigned)getpid()); /* different bots, different randomness */

    static Bot bot;
    pthread_mutex_init(&bot.lock, NULL);
    bot.fd = tcp_connect(cfg.host, cfg.port);
    if (bot.fd < 0) {
        return 1;
    }
    printf("connected to %s:%u, trading %s\n", cfg.host, (unsigned)cfg.port, cfg.symbol);
    fflush(stdout);

    pthread_t reader;
    pthread_create(&reader, NULL, reader_thread, &bot);

    /* Order ids only need to be unique per connection, so 1, 2, 3, ... */
    OrderId next_id = 1;
    for (long sent = 0; !atomic_load(&g_stop) && (cfg.count == 0 || sent < cfg.count); sent++) {
        int r;
        if (cfg.mode == MODE_RANDOM) {
            r = random_step(&bot, &cfg, next_id++);
        } else {
            Side side = (cfg.mode == MODE_BUY) ? SIDE_BUY : SIDE_SELL;
            r = send_order(&bot, &cfg, next_id++, side, cfg.price, cfg.qty, 0);
        }
        if (r != 1) {
            break; /* connection lost */
        }
        if (cfg.count == 0 || sent + 1 < cfg.count) {
            nap(cfg.interval_ms);
        }
    }

    /* Done sending: wait (for fills) for linger_s, or until Ctrl-C. */
    if (cfg.linger_s >= 0) {
        nap(cfg.linger_s * 1000);
    } else {
        while (!atomic_load(&g_stop)) {
            nap(200);
        }
    }

    /* Wake the reader (its recv returns 0), wait for it, report.
     * Set g_stop first so the reader knows WE are the ones hanging up. */
    atomic_store(&g_stop, 1);
    shutdown(bot.fd, SHUT_RDWR);
    pthread_join(reader, NULL);
    close(bot.fd);
    printf("bye: %ld fill(s), position=%lld, cash=%.2f\n", bot.fills, bot.position,
           (double)bot.cash / 100.0);
    pthread_mutex_destroy(&bot.lock);
    return 0;
}
