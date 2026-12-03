/*
 * exchange - the exchange program: threads around the engine.
 *
 *   main thread         accept() new traders, Ctrl-C shutdown
 *   client thread x N   one per connection: read 32-byte messages -> queue
 *   market-data thread  read SUBSCRIBE datagrams from UDP -> queue
 *   engine thread       pop -> engine_handle -> TCP replies, UDP market data,
 *                       trades.csv. The ONLY thread that writes to a socket.
 *
 * Usage: ./exchange [--port 9000] [--md-port 9001] [--symbols FILE]
 *                   [--trades trades.csv] [--eod eod.csv]
 *                   [--max-order-qty N] [--max-pos N] [--self-trade-prevention]
 */
#include <errno.h>
#include <getopt.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "engine.h"
#include "exchange/net.h"
#include "exchange/udp.h"
#include "exchange/queue.h"
#include "symbols.h"

#define QUEUE_CAPACITY 1024

/* Set by the signal handler. A lock-free atomic is safe to write from a
 * handler and to read from any thread. */
static atomic_int g_stop = 0;

/* One connection slot. Shared by the accept loop and the engine thread. */
typedef struct {
    bool in_use;
    int fd;
    pthread_t reader;
    bool has_reader;
} Client;

typedef struct {
    Queue *queue;              /* events for the engine thread (owned) */
    Engine engine;
    int md_fd;                 /* UDP socket: read by md thread, written by engine */
    pthread_mutex_t lock;      /* protects clients[] and active */
    pthread_cond_t all_gone;   /* signalled when active drops to 0 */
    Client clients[MAX_CLIENTS];
    int active;
} Server;

typedef struct {
    Server *srv;
    uint32_t conn;
} ReaderArg;

/* Signal handler: only set the flag. */
static void on_signal(int sig) {
    (void)sig;
    atomic_store(&g_stop, 1);
}

/* ---- EngineIO callbacks (all run on the engine thread) ----------------- */

/* TCP reply. A failed send is ignored: the client thread will see the
 * connection die and report EV_DISCONNECT. */
static void io_send(uint32_t conn, const Message *msg, void *ctx) {
    Server *srv = ctx;
    pthread_mutex_lock(&srv->lock);
    int fd = srv->clients[conn].in_use ? srv->clients[conn].fd : -1;
    pthread_mutex_unlock(&srv->lock);
    if (fd >= 0) {
        (void)send_msg(fd, msg);
    }
}

/* Drop a connection (bad LOGIN). shutdown() wakes its client thread, which
 * then reports EV_DISCONNECT like for any other close. The REJECT sent just
 * before is already in the kernel buffer and still gets delivered. */
static void io_close(uint32_t conn, void *ctx) {
    Server *srv = ctx;
    pthread_mutex_lock(&srv->lock);
    if (srv->clients[conn].in_use) {
        shutdown(srv->clients[conn].fd, SHUT_RDWR);
    }
    pthread_mutex_unlock(&srv->lock);
}

/* UDP market data to one subscriber. Lost datagrams are part of UDP. */
static void io_publish(const NetAddr *to, const Message *msg, void *ctx) {
    Server *srv = ctx;
    (void)udp_send_msg(srv->md_fd, to, msg);
}

/* ---- threads ----------------------------------------------------------- */

/* Client thread: read whole messages, push them; on close push EV_DISCONNECT. */
static void *client_thread(void *arg) {
    ReaderArg ra = *(ReaderArg *)arg;
    free(arg);
    /* Taking the lock also waits until add_client() has recorded this thread. */
    pthread_mutex_lock(&ra.srv->lock);
    int fd = ra.srv->clients[ra.conn].fd;
    pthread_mutex_unlock(&ra.srv->lock);

    for (;;) {
        uint8_t wire[MSG_SIZE];
        if (recv_all(fd, wire, MSG_SIZE) != 1) {
            break; /* closed or error */
        }
        Event ev;
        memset(&ev, 0, sizeof ev);
        ev.type = EV_MESSAGE;
        ev.conn = ra.conn;
        ev.bad_type = (msg_decode(wire, &ev.msg) != 0);
        if (queue_push(ra.srv->queue, &ev) != 0) {
            return NULL; /* queue closed: shutting down */
        }
    }
    Event bye;
    memset(&bye, 0, sizeof bye);
    bye.type = EV_DISCONNECT;
    bye.conn = ra.conn;
    (void)queue_push(ra.srv->queue, &bye);
    return NULL;
}

/* After the engine processed EV_DISCONNECT: join the client thread, close
 * the socket, free the slot. Runs on the engine thread. */
static void release_client(Server *srv, uint32_t conn) {
    pthread_mutex_lock(&srv->lock);
    Client c = srv->clients[conn];
    pthread_mutex_unlock(&srv->lock);
    if (c.has_reader) {
        pthread_join(c.reader, NULL); /* it has already pushed its last event */
    }
    close(c.fd);
    pthread_mutex_lock(&srv->lock);
    srv->clients[conn].in_use = false;
    srv->clients[conn].has_reader = false;
    srv->clients[conn].fd = -1;
    srv->active--;
    if (srv->active == 0) {
        pthread_cond_broadcast(&srv->all_gone);
    }
    pthread_mutex_unlock(&srv->lock);
}

/* Engine thread: the single consumer of the queue. */
static void *engine_thread(void *arg) {
    Server *srv = arg;
    Event ev;
    while (queue_pop(srv->queue, &ev) == 0) {
        engine_handle(&srv->engine, &ev);
        if (ev.type == EV_DISCONNECT) {
            release_client(srv, ev.conn);
        }
    }
    return NULL;
}

/* Market-data thread: read SUBSCRIBE datagrams, push them to the engine.
 * poll() with a timeout so it notices Ctrl-C. */
static void *market_data_thread(void *arg) {
    Server *srv = arg;
    while (!atomic_load(&g_stop)) {
        struct pollfd pfd = {.fd = srv->md_fd, .events = POLLIN};
        if (poll(&pfd, 1, 200) <= 0) {
            continue;
        }
        Event ev;
        memset(&ev, 0, sizeof ev);
        ev.type = EV_SUBSCRIBE;
        if (udp_recv_msg(srv->md_fd, &ev.msg, &ev.from, MSG_DONTWAIT) != 1) {
            continue; /* wrong size or nothing there: ignore */
        }
        if (ev.msg.type == MSG_SUBSCRIBE && queue_push(srv->queue, &ev) != 0) {
            break;
        }
    }
    return NULL;
}

/* Take a free slot and start its client thread. False if all slots are taken. */
static bool add_client(Server *srv, int fd) {
    pthread_mutex_lock(&srv->lock);
    int slot = -1;
    for (int i = 0; i < MAX_CLIENTS && slot < 0; i++) {
        if (!srv->clients[i].in_use) {
            slot = i;
        }
    }
    if (slot < 0) {
        pthread_mutex_unlock(&srv->lock);
        return false;
    }
    srv->clients[slot].in_use = true;
    srv->clients[slot].fd = fd;
    srv->clients[slot].has_reader = false;
    srv->active++;
    pthread_mutex_unlock(&srv->lock);

    /* EV_CONNECT goes in BEFORE the client thread can push anything. */
    Event hello;
    memset(&hello, 0, sizeof hello);
    hello.type = EV_CONNECT;
    hello.conn = (uint32_t)slot;
    (void)queue_push(srv->queue, &hello);

    ReaderArg *ra = malloc(sizeof *ra);
    if (ra != NULL) {
        ra->srv = srv;
        ra->conn = (uint32_t)slot;
        pthread_t th;
        /* Hold the lock across create + record: the new thread's first step
         * takes this lock, so it cannot disconnect (and get its slot freed)
         * before `reader` is recorded. */
        pthread_mutex_lock(&srv->lock);
        if (pthread_create(&th, NULL, client_thread, ra) == 0) {
            srv->clients[slot].reader = th;
            srv->clients[slot].has_reader = true;
            pthread_mutex_unlock(&srv->lock);
            return true;
        }
        pthread_mutex_unlock(&srv->lock);
        free(ra);
    }
    /* No thread: treat it as an immediate hang-up. */
    fprintf(stderr, "could not start a thread for slot %d\n", slot);
    Event bye;
    memset(&bye, 0, sizeof bye);
    bye.type = EV_DISCONNECT;
    bye.conn = (uint32_t)slot;
    (void)queue_push(srv->queue, &bye);
    return true;
}

/* ---- command line ------------------------------------------------------ */

typedef struct {
    uint16_t port, md_port;
    const char *symbols_file, *trades_path, *eod_path;
    EngineConfig cfg;
} Options;

static void usage(const char *prog) {
    fprintf(stderr,
            "usage: %s [--port N] [--md-port N] [--symbols FILE] [--trades FILE] [--eod FILE]\n"
            "          [--max-order-qty N] [--max-pos N] [--self-trade-prevention]\n", prog);
}

/* Parse a whole decimal number into [min, max]. */
static bool parse_num(const char *s, long long min, long long max, long long *out) {
    char *end = NULL;
    errno = 0;
    long long v = strtoll(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0' || v < min || v > max) {
        return false;
    }
    *out = v;
    return true;
}

/* Returns 0 if OK, 1 for --help, -1 on error. */
static int parse_options(int argc, char **argv, Options *o) {
    memset(o, 0, sizeof *o);
    o->port = 9000;
    o->md_port = 9001;
    o->trades_path = "trades.csv";
    o->eod_path = "eod.csv";
    static const struct option longopts[] = {
        {"port", required_argument, NULL, 'p'},
        {"md-port", required_argument, NULL, 'm'},
        {"symbols", required_argument, NULL, 's'},
        {"trades", required_argument, NULL, 't'},
        {"eod", required_argument, NULL, 'e'},
        {"max-order-qty", required_argument, NULL, 'q'},
        {"max-pos", required_argument, NULL, 'P'},
        {"self-trade-prevention", no_argument, NULL, 'x'},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0},
    };
    int c;
    long long v;
    while ((c = getopt_long(argc, argv, "h", longopts, NULL)) != -1) {
        switch (c) {
        case 'p': if (!parse_num(optarg, 0, 65535, &v)) return -1; o->port = (uint16_t)v; break;
        case 'm': if (!parse_num(optarg, 0, 65535, &v)) return -1; o->md_port = (uint16_t)v; break;
        case 's': o->symbols_file = optarg; break;
        case 't': o->trades_path = optarg; break;
        case 'e': o->eod_path = optarg; break;
        case 'q': if (!parse_num(optarg, 0, UINT32_MAX, &v)) return -1; o->cfg.max_order_qty = (Qty)v; break;
        case 'P': if (!parse_num(optarg, 0, INT64_MAX, &v)) return -1; o->cfg.max_pos = v; break;
        case 'x': o->cfg.self_trade_prevention = true; break;
        case 'h': return 1;
        default: return -1;
        }
    }
    if (optind != argc) {
        return -1;
    }
    if (o->symbols_file != NULL) {
        char err[256];
        int n = symbols_load(o->symbols_file, o->cfg.symbols, MAX_SYMBOLS, err, sizeof err);
        if (n < 0) {
            fprintf(stderr, "%s\n", err);
            return -1;
        }
        o->cfg.nsymbols = n;
    } else {
        snprintf(o->cfg.symbols[0].name, sizeof o->cfg.symbols[0].name, "ACME");
        o->cfg.nsymbols = 1; /* core: at least ACME */
    }
    return 0;
}

/* ---- main --------------------------------------------------------------- */

int main(int argc, char **argv) {
    static Server srv; /* large: keep it off the stack */
    Options opt;
    int p = parse_options(argc, argv, &opt);
    if (p != 0) {
        usage(argv[0]);
        return p > 0 ? 0 : 2;
    }

    /* Ctrl-C / kill -> g_stop. No SA_RESTART: blocking calls return EINTR. */
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGINT, &sa, NULL) != 0 || sigaction(SIGTERM, &sa, NULL) != 0) {
        perror("sigaction");
        return 1;
    }
    signal(SIGPIPE, SIG_IGN); /* a bot quitting must not kill the exchange */

    FILE *trades = fopen(opt.trades_path, "w");
    if (trades == NULL) {
        perror(opt.trades_path);
        return 1;
    }
    int lfd = tcp_listen(opt.port, 16); /* up to 16 connections waiting in accept() */
    srv.md_fd = udp_bind(opt.md_port);
    if (lfd < 0 || srv.md_fd < 0) {
        if (lfd >= 0) close(lfd);
        if (srv.md_fd >= 0) close(srv.md_fd);
        fclose(trades);
        return 1;
    }
    srv.queue = queue_create(QUEUE_CAPACITY, sizeof(Event));
    if (srv.queue == NULL) {
        fprintf(stderr, "queue_create failed\n");
        close(lfd);
        close(srv.md_fd);
        fclose(trades);
        return 1;
    }
    EngineIO io = {io_send, io_close, io_publish, &srv};
    if (engine_init(&srv.engine, &opt.cfg, &io, trades, stdout) != 0) {
        fprintf(stderr, "engine_init: out of memory\n");
        queue_destroy(srv.queue);
        close(lfd);
        close(srv.md_fd);
        fclose(trades);
        return 1;
    }
    /* pthread_*_init return 0 on success or an error number (they do not set
     * errno). If either fails, undo everything set up so far and exit. */
    int rc = pthread_mutex_init(&srv.lock, NULL);
    if (rc != 0) {
        fprintf(stderr, "pthread_mutex_init: %s\n", strerror(rc));
        engine_destroy(&srv.engine);
        queue_destroy(srv.queue);
        close(lfd);
        close(srv.md_fd);
        fclose(trades);
        return 1;
    }
    rc = pthread_cond_init(&srv.all_gone, NULL);
    if (rc != 0) {
        fprintf(stderr, "pthread_cond_init: %s\n", strerror(rc));
        pthread_mutex_destroy(&srv.lock);
        engine_destroy(&srv.engine);
        queue_destroy(srv.queue);
        close(lfd);
        close(srv.md_fd);
        fclose(trades);
        return 1;
    }
    for (int i = 0; i < MAX_CLIENTS; i++) {
        srv.clients[i].fd = -1;
    }

    pthread_t engine_th, md_th;
    /* If a thread cannot start, free everything set up so far (same idea as
     * above) instead of returning with the queue, engine and sockets open. */
    rc = pthread_create(&engine_th, NULL, engine_thread, &srv);
    if (rc != 0) {
        fprintf(stderr, "cannot start engine thread: %s\n", strerror(rc));
        pthread_cond_destroy(&srv.all_gone);
        pthread_mutex_destroy(&srv.lock);
        engine_destroy(&srv.engine);
        queue_destroy(srv.queue);
        close(lfd);
        close(srv.md_fd);
        fclose(trades);
        return 1;
    }
    rc = pthread_create(&md_th, NULL, market_data_thread, &srv);
    if (rc != 0) {
        fprintf(stderr, "cannot start market-data thread: %s\n", strerror(rc));
        queue_close(srv.queue);         /* wakes the engine thread so it ends */
        pthread_join(engine_th, NULL);
        pthread_cond_destroy(&srv.all_gone);
        pthread_mutex_destroy(&srv.lock);
        engine_destroy(&srv.engine);
        queue_destroy(srv.queue);
        close(lfd);
        close(srv.md_fd);
        fclose(trades);
        return 1;
    }
    printf("exchange: orders on TCP %u, market data on UDP %u, %d symbol(s), trades -> %s\n",
           (unsigned)tcp_local_port(lfd), (unsigned)tcp_local_port(srv.md_fd),
           opt.cfg.nsymbols, opt.trades_path);
    fflush(stdout);

    /* Accept loop; poll() with a timeout so g_stop is re-checked. */
    while (!atomic_load(&g_stop)) {
        struct pollfd pfd = {.fd = lfd, .events = POLLIN};
        if (poll(&pfd, 1, 200) <= 0) {
            continue;
        }
        int cfd = tcp_accept(lfd);
        if (cfd < 0) {
            continue;
        }
        if (!add_client(&srv, cfd)) {
            fprintf(stderr, "too many connections, refusing one\n");
            close(cfd);
        }
    }

    /* ---- clean shutdown, in this order ---- */
    printf("\nshutting down...\n");
    fflush(stdout);
    close(lfd);                     /* 1. no new traders */
    pthread_join(md_th, NULL);      /* 2. no new subscribers */
    pthread_mutex_lock(&srv.lock);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (srv.clients[i].in_use) {
            shutdown(srv.clients[i].fd, SHUT_RDWR); /* 3. wake every client thread */
        }
    }
    while (srv.active > 0) {        /* 4. engine handles every disconnect */
        pthread_cond_wait(&srv.all_gone, &srv.lock);
    }
    pthread_mutex_unlock(&srv.lock);
    queue_close(srv.queue);        /* 5. engine drains and stops */
    pthread_join(engine_th, NULL);

    /* 6. S4 end-of-day report, then free and close everything. */
    printf("\nend of day:\n");
    engine_print_summary(&srv.engine, stdout);
    FILE *eod = fopen(opt.eod_path, "w");
    if (eod != NULL) {
        engine_write_eod(&srv.engine, eod);
        fclose(eod);
        printf("positions written to %s\n", opt.eod_path);
    } else {
        perror(opt.eod_path);
    }
    printf("%llu trade(s) written to %s\n", (unsigned long long)srv.engine.trade_id, opt.trades_path);
    engine_destroy(&srv.engine);
    queue_destroy(srv.queue);
    pthread_cond_destroy(&srv.all_gone);
    pthread_mutex_destroy(&srv.lock);
    close(srv.md_fd);
    fclose(trades);
    printf("shutdown complete\n");
    return 0;
}
