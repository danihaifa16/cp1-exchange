/*
 * launch - stretch goal X3: start N bots as separate processes and collect
 * each one's final P&L through a pipe (Session 20: fork, exec, pipes).
 *
 *   ./launch --bots 4 [--port 9000] [--md-port 9001] [--host H] [--symbol ACME]
 *            [--duration 20] [--prefix bot] [--bot ./build/bot]
 *
 * For every bot:
 *   pipe()   one pipe per child: the child writes, the launcher reads
 *   fork()   the child is a copy of the launcher...
 *   dup2()   ...whose stdout becomes the pipe's write end...
 *   execv()  ...and which then BECOMES the bot program (with its own options)
 * The launcher reads all the pipes at once with poll(): a child whose pipe
 * fills up (about 64 KB) would block until someone reads it, so reading one
 * pipe to the end before the next could deadlock. Then waitpid() collects
 * every child, so none is left a zombie, and the table is printed.
 *
 * Bots alternate strategies (mm with different spreads, random) so the run
 * shows how parameters change the result.
 */
#include <errno.h>
#include <getopt.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "exchange/money.h"
#include "exchange/types.h"

#define MAX_BOTS 32

typedef struct {
    pid_t pid;
    int fd;           /* read end of this child's pipe, -1 once it hit EOF */
    char name[32];    /* "<prefix><n>": at most 8 chars (parse_options checks) */
    char strategy[32];
    char *out;        /* everything the child printed (malloc'd, grows) */
    size_t len, cap;
    int status;       /* from waitpid */
} Child;

typedef struct {
    const char *host, *symbol, *prefix, *bot_path;
    char port[8], md_port[8], duration[16];
    int nbots;
} Options;

/* Ctrl-C reaches every process in the terminal's group: the bots cancel
 * their orders and print their report. The launcher must NOT die then, or
 * nobody would read those reports: it only notes the signal. */
static volatile sig_atomic_t g_interrupted = 0;
static void on_sigint(int sig) {
    (void)sig;
    g_interrupted = 1;
}

/* Append n bytes to a child's output buffer, doubling it with realloc. */
static int append(Child *c, const char *buf, size_t n) {
    if (c->len + n + 1 > c->cap) {
        size_t cap = c->cap ? c->cap : 1024;
        while (c->len + n + 1 > cap) {
            cap *= 2;
        }
        char *bigger = realloc(c->out, cap);
        if (bigger == NULL) {
            return -1; /* the old buffer is still valid and still ours */
        }
        c->out = bigger;
        c->cap = cap;
    }
    memcpy(c->out + c->len, buf, n);
    c->len += n;
    c->out[c->len] = '\0';
    return 0;
}

/* The child's half: wire the pipe to stdout and become the bot. Never returns. */
static void run_child(const Options *o, int i, int write_fd, const Child *kids, int nkids) {
    /* Close the read ends inherited from earlier children: an open copy of
     * a write or read end in the wrong process keeps a pipe alive. */
    for (int k = 0; k < nkids; k++) {
        if (kids[k].fd >= 0) {
            close(kids[k].fd);
        }
    }
    if (dup2(write_fd, STDOUT_FILENO) < 0) {
        perror("dup2");
        _exit(127);
    }
    close(write_fd); /* stdout is now the only write end this process holds */

    char name[32], spread[16], seed[16]; /* roomy: the compiler cannot see our limits */
    snprintf(name, sizeof name, "%s%d", o->prefix, i + 1);
    snprintf(spread, sizeof spread, "%d", 1 + i % 3);
    snprintf(seed, sizeof seed, "%d", 1000 + i);
    const char *strategy = (i % 4 == 3) ? "random" : "mm";
    char *const argv[] = {
        (char *)o->bot_path, "--name", name, "--host", (char *)o->host,
        "--port", (char *)o->port, "--md-port", (char *)o->md_port,
        "--symbol", (char *)o->symbol, "--strategy", (char *)strategy,
        "--spread", spread, "--seed", seed, "--duration", (char *)o->duration,
        "--quiet", NULL,
    };
    execv(o->bot_path, argv);
    /* Only reached if exec failed: the child must not carry on as a launcher. */
    perror(o->bot_path);
    _exit(127);
}

/* "ana,ACME position=-19 cash=1893.29 mark=99.27 pnl=7.16" -> fields. */
static bool find_report(const Child *c, char *position, char *cash, char *pnl, size_t size) {
    if (c->out == NULL) {
        return false;
    }
    char key[40];
    snprintf(key, sizeof key, "%s,", c->name);
    for (const char *line = c->out; line != NULL && *line != '\0';) {
        const char *end = strchr(line, '\n');
        if (strncmp(line, key, strlen(key)) == 0 && strstr(line, " pnl=") != NULL) {
            char buf[256];
            size_t n = end ? (size_t)(end - line) : strlen(line);
            if (n >= sizeof buf) n = sizeof buf - 1;
            memcpy(buf, line, n);
            buf[n] = '\0';
            const char *p = strstr(buf, "position="), *k = strstr(buf, "cash="), *l = strstr(buf, "pnl=");
            if (p && k && l && sscanf(p, "position=%31s", position) == 1 &&
                sscanf(k, "cash=%31s", cash) == 1 && sscanf(l, "pnl=%31s", pnl) == 1) {
                (void)size;
                return true;
            }
        }
        line = end ? end + 1 : NULL;
    }
    return false;
}

/* "-12.34" -> -1234 ticks (money.c parses only non-negative prices). */
static int parse_money(const char *s, int64_t *out) {
    Price p;
    bool neg = (*s == '-');
    if (parse_price(neg ? s + 1 : s, &p) != 0) {
        return -1;
    }
    *out = neg ? -(int64_t)p : (int64_t)p;
    return 0;
}

static int parse_options(int argc, char **argv, Options *o) {
    o->host = "localhost";
    o->symbol = "ACME";
    o->prefix = "bot";
    o->bot_path = NULL;
    snprintf(o->port, sizeof o->port, "9000");
    snprintf(o->md_port, sizeof o->md_port, "9001");
    snprintf(o->duration, sizeof o->duration, "20");
    o->nbots = 4;
    static const struct option longopts[] = {
        {"bots", required_argument, NULL, 'n'},   {"host", required_argument, NULL, 'H'},
        {"port", required_argument, NULL, 'p'},   {"md-port", required_argument, NULL, 'm'},
        {"symbol", required_argument, NULL, 's'}, {"duration", required_argument, NULL, 'd'},
        {"prefix", required_argument, NULL, 'x'}, {"bot", required_argument, NULL, 'b'},
        {NULL, 0, NULL, 0},
    };
    int c;
    while ((c = getopt_long(argc, argv, "", longopts, NULL)) != -1) {
        char *end = NULL;
        long v;
        switch (c) {
        case 'n':
            v = strtol(optarg, &end, 10);
            if (*end != '\0' || v < 1 || v > MAX_BOTS) return -1;
            o->nbots = (int)v;
            break;
        case 'H': o->host = optarg; break;
        case 'p': snprintf(o->port, sizeof o->port, "%s", optarg); break;
        case 'm': snprintf(o->md_port, sizeof o->md_port, "%s", optarg); break;
        case 's': o->symbol = optarg; break;
        case 'd': snprintf(o->duration, sizeof o->duration, "%s", optarg); break;
        case 'x': o->prefix = optarg; break;
        case 'b': o->bot_path = optarg; break;
        default: return -1;
        }
    }
    /* Names are at most 8 characters: prefix + up to two digits. */
    if (optind != argc || strlen(o->prefix) == 0 || strlen(o->prefix) > SYMBOL_LEN - 2) {
        return -1;
    }
    return 0;
}

int main(int argc, char **argv) {
    static Options o;
    if (parse_options(argc, argv, &o) != 0) {
        fprintf(stderr, "usage: %s [--bots N(1-%d)] [--host H] [--port N] [--md-port N] "
                        "[--symbol S] [--duration S] [--prefix NAME] [--bot PATH]\n",
                argv[0], MAX_BOTS);
        return 2;
    }
    /* Default: the bot sitting next to this program (build/launch -> build/bot). */
    static char bot_path[1024];
    if (o.bot_path == NULL) {
        const char *slash = strrchr(argv[0], '/');
        int dir = slash ? (int)(slash - argv[0]) : 1;
        snprintf(bot_path, sizeof bot_path, "%.*s/bot", dir, slash ? argv[0] : ".");
        o.bot_path = bot_path;
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sigint;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGINT, &sa, NULL) != 0) {
        perror("sigaction");
        return 1;
    }

    static Child kids[MAX_BOTS];
    int started = 0;
    for (int i = 0; i < o.nbots; i++) {
        int fds[2];
        if (pipe(fds) != 0) {
            perror("pipe");
            break;
        }
        pid_t pid = fork();
        if (pid < 0) {
            perror("fork");
            close(fds[0]);
            close(fds[1]);
            break;
        }
        if (pid == 0) {              /* child */
            close(fds[0]);           /* the child only writes */
            run_child(&o, i, fds[1], kids, started);
        }
        close(fds[1]);               /* parent: only reads; keeping this open would mean no EOF */
        Child *c = &kids[started++];
        c->pid = pid;
        c->fd = fds[0];
        snprintf(c->name, sizeof c->name, "%s%d", o.prefix, i + 1);
        if (i % 4 == 3) {
            snprintf(c->strategy, sizeof c->strategy, "random");
        } else {
            snprintf(c->strategy, sizeof c->strategy, "mm spread %d", 1 + i % 3);
        }
    }
    printf("launched %d bot(s) for %s s on %s:%s\n", started, o.duration, o.host, o.port);
    fflush(stdout);

    /* Read every pipe until all reach EOF (each child exits or crashes). */
    int open_pipes = started;
    while (open_pipes > 0) {
        struct pollfd pfd[MAX_BOTS];
        for (int k = 0; k < started; k++) {
            pfd[k].fd = kids[k].fd; /* poll() ignores negative fds */
            pfd[k].events = POLLIN;
            pfd[k].revents = 0;
        }
        if (poll(pfd, (nfds_t)started, -1) < 0) {
            if (errno == EINTR) {
                continue; /* Ctrl-C: keep collecting the reports */
            }
            perror("poll");
            break;
        }
        for (int k = 0; k < started; k++) {
            if (pfd[k].revents == 0) {
                continue;
            }
            char buf[4096];
            ssize_t n = read(kids[k].fd, buf, sizeof buf);
            if (n > 0) {
                if (append(&kids[k], buf, (size_t)n) != 0) {
                    fprintf(stderr, "out of memory reading %s\n", kids[k].name);
                }
            } else if (n == 0 || errno != EINTR) {
                close(kids[k].fd); /* EOF: the child has closed its stdout */
                kids[k].fd = -1;
                open_pipes--;
            }
        }
    }

    /* Collect every child: no zombies. */
    for (int k = 0; k < started; k++) {
        while (waitpid(kids[k].pid, &kids[k].status, 0) < 0) {
            if (errno != EINTR) {
                perror("waitpid");
                kids[k].status = -1;
                break;
            }
        }
    }

    printf("\n%-8s %-16s %-10s %10s %12s %10s\n", "bot", "strategy", "exit", "position", "cash", "pnl");
    int64_t total = 0;
    int failed = 0;
    for (int k = 0; k < started; k++) {
        const Child *c = &kids[k];
        char exitbuf[16];
        if (c->status >= 0 && WIFEXITED(c->status)) {
            snprintf(exitbuf, sizeof exitbuf, "exit %d", WEXITSTATUS(c->status));
        } else if (c->status >= 0 && WIFSIGNALED(c->status)) {
            snprintf(exitbuf, sizeof exitbuf, "signal %d", WTERMSIG(c->status));
        } else {
            snprintf(exitbuf, sizeof exitbuf, "?");
        }
        char position[32] = "-", cash[32] = "-", pnl[32] = "-";
        int64_t ticks = 0;
        if (find_report(c, position, cash, pnl, sizeof pnl) && parse_money(pnl, &ticks) == 0) {
            total += ticks;
        } else {
            failed++;
        }
        printf("%-8s %-16s %-10s %10s %12s %10s\n", c->name, c->strategy, exitbuf, position, cash, pnl);
    }
    char sum[32];
    printf("%-8s %-16s %-10s %10s %12s %10s\n", "total", "", "", "", "", format_money(total, sum, sizeof sum));
    if (g_interrupted) {
        printf("(interrupted with Ctrl-C: the bots stopped early)\n");
    }
    for (int k = 0; k < started; k++) {
        free(kids[k].out);
    }
    return (failed == 0 && started == o.nbots) ? 0 : 1;
}
