/*
 * bot - connects, logs in, subscribes to market data and trades.
 *
 * One thread with poll() (design decision for the report): the bot waits on
 * the TCP socket, the UDP socket and its timer at the same time, and on each
 * wake-up reads EVERYTHING that is waiting, so it never falls behind the feed.
 * With one thread there is nothing to lock.
 *
 * Usage: ./bot --name NAME [--host localhost] [--port 9000] [--md-port 9001]
 *              [--symbol ACME] [--strategy random|mm|buy|sell]
 *              [--interval-ms 500] [--qty 10] [--max-pos 100] [--price 100.00]
 *              [--spread 5] [--skew 2] [--requote 2] [--count 1] [--duration S] [--seed N] [--quiet]
 */
#include <errno.h>
#include <getopt.h>
#include <poll.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "bot.h"
#include "exchange/money.h"
#include "exchange/net.h"
#include "exchange/udp.h"

static atomic_int g_stop = 0;

static void on_signal(int sig) {
    (void)sig;
    atomic_store(&g_stop, 1);
}

/* Milliseconds on a clock that never jumps (for timers). */
static int64_t mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* If the exchange disappears without its "connection closed" reaching us
 * (seen in a practice session over a phone hotspot), recv() would wait
 * forever and the bot would never print its summary. TCP keepalive makes
 * the operating system probe an idle connection: after 10 s of silence,
 * 3 probes 5 s apart. A dead exchange answers with a reset or not at all,
 * recv() then fails, and the bot ends normally. A live exchange just
 * answers the probes. */
static void enable_keepalive(int fd) {
    int one = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof one) != 0) {
        perror("SO_KEEPALIVE");
        return;
    }
    int idle = 10, intvl = 5, cnt = 3;
#if defined(TCP_KEEPALIVE)
    (void)setsockopt(fd, IPPROTO_TCP, TCP_KEEPALIVE, &idle, sizeof idle); /* macOS */
#elif defined(TCP_KEEPIDLE)
    (void)setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof idle);  /* Linux */
#else
    (void)idle;
#endif
#ifdef TCP_KEEPINTVL
    (void)setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &intvl, sizeof intvl);
#else
    (void)intvl;
#endif
#ifdef TCP_KEEPCNT
    (void)setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &cnt, sizeof cnt);
#else
    (void)cnt;
#endif
}

/* BotSendFn: the core sends through the TCP socket. */
static int tcp_send(const Message *m, void *ctx) {
    return send_msg(*(int *)ctx, m) == 0 ? 1 : -1; /* send_msg: 0 = sent */
}

typedef struct {
    const char *host, *name, *symbol, *strategy;
    const char *ledger; /* our trade ledger; NULL = <name>-trades.csv */
    uint16_t port, md_port;
    long duration_s; /* 0 = until Ctrl-C */
    bool quiet;
    BotParams p;
} Options;

static void usage(const char *prog) {
    fprintf(stderr,
            "usage: %s --name NAME [--host H] [--port N] [--md-port N] [--symbol S]\n"
            "          [--strategy mm|random|buy|sell] [--interval-ms N] [--qty N]\n"
            "          [--max-pos N] [--price P] [--spread TICKS] [--skew TICKS] [--requote TICKS]\n"
            "          [--count N] [--duration S] [--seed N] [--quiet]\n"
            "          [--ledger FILE] [--backoff-ms N] [--max-traded SHARES]\n", prog);
}

/* Whole number in [min, max]. */
static bool num(const char *s, long long min, long long max, long long *out) {
    char *end = NULL;
    errno = 0;
    long long v = strtoll(s, &end, 10);
    if (errno || end == s || *end || v < min || v > max) {
        return false;
    }
    *out = v;
    return true;
}

static int parse_options(int argc, char **argv, Options *o) {
    memset(o, 0, sizeof *o);
    o->host = "localhost";
    o->port = 9000;
    o->md_port = 9001;
    o->symbol = "ACME";
    o->strategy = "random"; /* so two bots with no options trade with each other */
    o->p.interval_ms = 500;
    o->p.qty = 10;
    o->p.max_pos = 100;
    o->p.price = 10000;
    o->p.spread = 5;
    o->p.skew = 2;
    o->p.requote = 2;
    o->p.backoff_ms = 2000;
    o->p.max_traded = 0; /* no cap unless asked */
    o->p.count = 1;
    o->p.seed = (unsigned)time(NULL) ^ (unsigned)getpid();
    static const struct option longopts[] = {
        {"name", required_argument, NULL, 'n'},     {"host", required_argument, NULL, 'H'},
        {"port", required_argument, NULL, 'p'},     {"md-port", required_argument, NULL, 'm'},
        {"symbol", required_argument, NULL, 's'},   {"strategy", required_argument, NULL, 'S'},
        {"interval-ms", required_argument, NULL, 'i'}, {"qty", required_argument, NULL, 'q'},
        {"max-pos", required_argument, NULL, 'M'},  {"price", required_argument, NULL, 'P'},
        {"spread", required_argument, NULL, 'w'},   {"skew", required_argument, NULL, 'k'},
        {"requote", required_argument, NULL, 'R'},
        {"ledger", required_argument, NULL, 'L'},
        {"backoff-ms", required_argument, NULL, 'B'},
        {"max-traded", required_argument, NULL, 'T'},
        {"count", required_argument, NULL, 'c'},    {"duration", required_argument, NULL, 'd'},
        {"seed", required_argument, NULL, 'r'},     {"quiet", no_argument, NULL, 'Q'},
        {"help", no_argument, NULL, 'h'},           {NULL, 0, NULL, 0},
    };
    int c;
    long long v;
    while ((c = getopt_long(argc, argv, "h", longopts, NULL)) != -1) {
        switch (c) {
        case 'n': o->name = optarg; break;
        case 'H': o->host = optarg; break;
        case 'p': if (!num(optarg, 1, 65535, &v)) return -1; o->port = (uint16_t)v; break;
        case 'm': if (!num(optarg, 1, 65535, &v)) return -1; o->md_port = (uint16_t)v; break;
        case 's': o->symbol = optarg; break;
        case 'S': o->strategy = optarg; break;
        case 'i': if (!num(optarg, 1, 3600000, &v)) return -1; o->p.interval_ms = (long)v; break;
        case 'q': if (!num(optarg, 1, UINT32_MAX, &v)) return -1; o->p.qty = (Qty)v; break;
        case 'M': if (!num(optarg, 0, INT64_MAX, &v)) return -1; o->p.max_pos = v; break;
        case 'P': if (parse_price(optarg, &o->p.price) != 0 || o->p.price == 0) return -1; break;
        case 'w': if (!num(optarg, 0, 1000000, &v)) return -1; o->p.spread = (Price)v; break;
        case 'k': if (!num(optarg, 0, 1000000, &v)) return -1; o->p.skew = (Price)v; break;
        case 'R': if (!num(optarg, 1, 1000000, &v)) return -1; o->p.requote = (Price)v; break;
        case 'L': o->ledger = optarg; break;
        case 'B': if (!num(optarg, 1, 600000, &v)) return -1; o->p.backoff_ms = (long)v; break;
        case 'T': if (!num(optarg, 0, INT64_MAX, &v)) return -1; o->p.max_traded = (uint64_t)v; break;
        case 'c': if (!num(optarg, 1, 1000000, &v)) return -1; o->p.count = (long)v; break;
        case 'd': if (!num(optarg, 0, 86400, &v)) return -1; o->duration_s = (long)v; break;
        case 'r': if (!num(optarg, 0, UINT32_MAX, &v)) return -1; o->p.seed = (unsigned)v; break;
        case 'Q': o->quiet = true; break;
        case 'h':
        default: return -1;
        }
    }
    if (o->name == NULL || o->name[0] == '\0' || strlen(o->name) > NAME_LEN ||
        strlen(o->symbol) > SYMBOL_LEN || strategy_by_name(o->strategy) == NULL || optind != argc) {
        return -1;
    }
    return 0;
}

/* Send LOGIN and wait for its answer. Returns 0 if accepted. */
static int do_login(int fd, const char *name) {
    Message m = {0};
    m.type = MSG_LOGIN;
    snprintf(m.symbol, sizeof m.symbol, "%s", name);
    if (send_msg(fd, &m) != 0) {
        return -1;
    }
    Message r;
    if (recv_msg(fd, &r) != 1) {
        fprintf(stderr, "exchange closed the connection during LOGIN\n");
        return -1;
    }
    if (r.type != MSG_ACK) {
        fprintf(stderr, "LOGIN refused (type %c, reason %u): name taken or invalid?\n", r.type, r.flags);
        return -1;
    }
    return 0;
}

/* Read every complete TCP message that is waiting. Returns -1 when the
 * exchange has closed the connection. */
static int drain_tcp(int fd, Bot *b) {
    for (;;) {
        struct pollfd p = {.fd = fd, .events = POLLIN};
        if (poll(&p, 1, 0) <= 0) {
            return 0; /* nothing more right now */
        }
        Message m;
        if (recv_msg(fd, &m) != 1) {
            return -1;
        }
        bot_on_message(b, &m);
    }
}

/* Read every datagram that is waiting (MSG_DONTWAIT: never block). */
static void drain_udp(int fd, Bot *b) {
    Message m;
    int r;
    while ((r = udp_recv_msg(fd, &m, NULL, MSG_DONTWAIT)) >= 0) {
        if (r == 1 && (m.type == MSG_QUOTE || m.type == MSG_TRADE)) {
            bot_on_market_data(b, &m);
        }
    }
}

int main(int argc, char **argv) {
    Options o;
    if (parse_options(argc, argv, &o) != 0) {
        usage(argv[0]);
        return 2;
    }
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    /* Between sessions the course exchange refuses connections: retry every
     * 3 s until it opens (announcement), so the bot can be started early.
     * Ctrl-C while waiting just exits. */
    int fd = tcp_connect(o.host, o.port);
    while (fd < 0 && !atomic_load(&g_stop)) {
        fprintf(stderr, "cannot connect to %s:%u, retrying in 3 s\n", o.host, o.port);
        sleep(3);
        fd = tcp_connect(o.host, o.port);
    }
    if (fd < 0) {
        return 1;
    }
    enable_keepalive(fd);
    if (do_login(fd, o.name) != 0) {
        close(fd);
        return 1;
    }
    int ufd = udp_bind(0);
    if (ufd >= 0) {
        /* Market data comes in bursts (every trade and quote of every bot).
         * A bigger receive buffer loses fewer datagrams while we are busy.
         * Best effort: the default still works if the OS refuses. */
        int rcvbuf = 4 * 1024 * 1024;
        (void)setsockopt(ufd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof rcvbuf);
    }
    NetAddr md;
    if (ufd < 0 || udp_resolve(o.host, o.md_port, &md) != 0) {
        close(fd);
        if (ufd >= 0) close(ufd);
        return 1;
    }

    static Bot bot;
    bot_init(&bot, o.name, o.symbol, &o.p, strategy_by_name(o.strategy), tcp_send, &fd);
    bot.verbose = !o.quiet;

    /* Our own trade ledger (S27): one line per FILL, to compare with the
     * exchange's trades.csv. "w" truncates at open: one file per run. */
    char ledger_path[64];
    if (o.ledger == NULL) {
        snprintf(ledger_path, sizeof ledger_path, "%s-trades.csv", o.name);
        o.ledger = ledger_path;
    }
    FILE *ledger = fopen(o.ledger, "w");
    if (ledger == NULL || bot_set_ledger(&bot, ledger) != 0) {
        perror(o.ledger);
        if (ledger != NULL) fclose(ledger);
        close(fd);
        close(ufd);
        return 1;
    }
    printf("%s logged in, trading %s with strategy '%s'\n", o.name, o.symbol, o.strategy);
    fflush(stdout);

    int64_t start = mono_ms(), next_tick = start, next_sub = start;
    bool exchange_gone = false;
    while (!atomic_load(&g_stop)) {
        int64_t now = mono_ms();
        if (o.duration_s > 0 && now - start >= o.duration_s * 1000) {
            break;
        }
        /* SUBSCRIBE at start, then about every 30 s for the whole session
         * (course announcement). Over the internet, a home or campus router
         * forgets a UDP "connection" that sends nothing for ~30-60 s, and the
         * exchange's datagrams would stop reaching us. Until the first
         * datagram arrives, retry every 5 s: the first SUBSCRIBE may be lost. */
        if (now >= next_sub) {
            Message s = {0};
            s.type = MSG_SUBSCRIBE;
            (void)udp_send_msg(ufd, &md, &s);
            next_sub = now + (bot.md_msgs == 0 ? 5000 : 30000);
        }
        if (now >= next_tick) {
            if (bot.strategy->on_timer != NULL) {
                bot.strategy->on_timer(&bot);
            }
            next_tick = now + o.p.interval_ms;
        }
        int wait = (int)(next_tick - mono_ms());
        struct pollfd pfd[2] = {{.fd = fd, .events = POLLIN}, {.fd = ufd, .events = POLLIN}};
        if (poll(pfd, 2, wait > 0 ? wait : 0) < 0 && errno != EINTR) {
            break;
        }
        if ((pfd[0].revents & (POLLIN | POLLHUP | POLLERR)) && drain_tcp(fd, &bot) < 0) {
            exchange_gone = true;
            break;
        }
        if (pfd[1].revents & POLLIN) {
            drain_udp(ufd, &bot);
        }
        if (fflush(stdout) != 0) {
            break;
        }
    }

    /* Leave cleanly: cancel what is open and wait for every answer, so no
     * FILL is still on its way when we print the final position. */
    if (exchange_gone) {
        printf("exchange closed the connection\n");
    } else if (bot.norders > 0) {
        bot_cancel_all(&bot);
        int64_t deadline = mono_ms() + 3000;
        while (bot.norders > 0 && mono_ms() < deadline) {
            struct pollfd p = {.fd = fd, .events = POLLIN};
            if (poll(&p, 1, 100) > 0 && drain_tcp(fd, &bot) < 0) {
                break;
            }
        }
    }
    close(fd);
    close(ufd);
    bot_report(&bot, stdout);
    printf("%s: %llu fill(s) written to %s\n", o.name, (unsigned long long)bot.ledger_rows, o.ledger);
    bot_set_ledger(&bot, NULL);
    if (fclose(ledger) != 0) {
        perror(o.ledger);
        return 1;
    }
    return 0;
}
