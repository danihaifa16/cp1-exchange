/*
 * exchange_main.c - the exchange program: threads around the engine.
 *
 *   main thread        accept() new clients, handle Ctrl-C shutdown
 *   reader thread x N  one per client: read 32-byte messages -> queue
 *   market-data thread push a TICK into the queue every 500 ms
 *   engine thread      pop events -> engine_handle -> replies, trades.csv
 *
 * Only the engine thread writes to client sockets and closes them.
 *
 * Usage: ./exchange [port] [trades.csv path]      (defaults: 9000, trades.csv)
 */
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "engine.h"
#include "net.h"
#include "queue.h"

#define QUEUE_CAPACITY 1024
#define TICK_MS 500

/* Set by the signal handler, read by every thread. An atomic int is safe
 * to write from a signal handler and to read from other threads. */
static atomic_int g_stop = 0;

/* One client slot. */
typedef struct {
    bool in_use;      /* slot taken (from accept until the engine releases it) */
    int fd;           /* its socket */
    pthread_t reader; /* its reader thread ... */
    bool has_reader;  /* ... if one was started */
} Client;

/* Everything the threads share. */
typedef struct {
    Queue queue;
    Engine engine;
    pthread_mutex_t lock;      /* protects clients[] and active */
    pthread_cond_t all_gone;   /* signalled when `active` drops to 0 */
    Client clients[MAX_CLIENTS];
    int active;                /* slots in use */
} Server;

/* Argument for a reader thread (pointer to the server + its slot). */
typedef struct {
    Server *srv;
    uint32_t conn;
} ReaderArg;

/* Signal handler: only set the flag (the only safe thing to do here). */
static void on_signal(int sig) {
    (void)sig;
    atomic_store(&g_stop, 1);
}

/* Sleep for `ms` milliseconds. */
static void sleep_ms(long ms) {
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
        /* interrupted: sleep the remaining time */
    }
}

/* SendFn for the engine: look up the client's socket and send. A failed
 * send is ignored: the reader thread will see the connection die and
 * report EV_DISCONNECT. */
static void server_send(uint32_t conn, const Message *msg, void *ctx) {
    Server *srv = ctx;
    pthread_mutex_lock(&srv->lock);
    int fd = srv->clients[conn].in_use ? srv->clients[conn].fd : -1;
    pthread_mutex_unlock(&srv->lock);
    if (fd >= 0) {
        send_msg(fd, msg);
    }
}

/* Reader thread: one per client. Turn each 32-byte message into an
 * EV_MESSAGE; when the connection ends, push EV_DISCONNECT and exit. */
static void *reader_thread(void *arg) {
    ReaderArg ra = *(ReaderArg *)arg; /* copy, then free the heap argument */
    free(arg);
    int fd;
    pthread_mutex_lock(&ra.srv->lock);
    fd = ra.srv->clients[ra.conn].fd;
    pthread_mutex_unlock(&ra.srv->lock);

    for (;;) {
        uint8_t wire[MSG_SIZE];
        if (recv_all(fd, wire, MSG_SIZE) != 1) {
            break; /* closed (0) or error (-1): either way this client is done */
        }
        Event ev;
        memset(&ev, 0, sizeof ev);
        ev.type = EV_MESSAGE;
        ev.conn = ra.conn;
        ev.bad_type = (msg_decode(wire, &ev.msg) != 0);
        if (!queue_push(&ra.srv->queue, &ev)) {
            return NULL; /* queue closed: exchange is shutting down */
        }
    }
    Event bye = {.type = EV_DISCONNECT, .conn = ra.conn};
    queue_push(&ra.srv->queue, &bye);
    return NULL;
}

/* Called by the engine thread after it processed EV_DISCONNECT:
 * join the (finished) reader, close the socket, free the slot. */
static void release_client(Server *srv, uint32_t conn) {
    pthread_mutex_lock(&srv->lock);
    Client c = srv->clients[conn];
    pthread_mutex_unlock(&srv->lock);

    if (c.has_reader) {
        pthread_join(c.reader, NULL); /* it already pushed its last event */
    }
    close(c.fd);

    pthread_mutex_lock(&srv->lock);
    srv->clients[conn].in_use = false;
    srv->clients[conn].fd = -1;
    srv->active--;
    if (srv->active == 0) {
        pthread_cond_broadcast(&srv->all_gone);
    }
    pthread_mutex_unlock(&srv->lock);
}

/* Engine thread: the single consumer. Runs until the queue is closed and empty. */
static void *engine_thread(void *arg) {
    Server *srv = arg;
    Event ev;
    while (queue_pop(&srv->queue, &ev)) {
        engine_handle(&srv->engine, &ev);
        if (ev.type == EV_DISCONNECT) {
            release_client(srv, ev.conn);
        }
    }
    return NULL;
}

/* Market-data thread: a TICK every TICK_MS until shutdown. */
static void *market_data_thread(void *arg) {
    Server *srv = arg;
    while (!atomic_load(&g_stop)) {
        for (int waited = 0; waited < TICK_MS && !atomic_load(&g_stop); waited += 50) {
            sleep_ms(50); /* short naps so Ctrl-C is noticed quickly */
        }
        Event ev = {.type = EV_TICK};
        if (atomic_load(&g_stop) || !queue_push(&srv->queue, &ev)) {
            break;
        }
    }
    return NULL;
}

/* Take a free slot for a new socket and start its reader thread.
 * Returns false if all slots are taken. */
static bool add_client(Server *srv, int fd) {
    pthread_mutex_lock(&srv->lock);
    int slot = -1;
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (!srv->clients[i].in_use) {
            slot = i;
            break;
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

    /* Tell the engine BEFORE the reader can push messages for this slot,
     * so EV_CONNECT is always the first event of a connection. */
    Event hello = {.type = EV_CONNECT, .conn = (uint32_t)slot};
    queue_push(&srv->queue, &hello);

    ReaderArg *ra = malloc(sizeof *ra);
    pthread_t th;
    if (ra != NULL) {
        ra->srv = srv;
        ra->conn = (uint32_t)slot;
        /* Hold the lock while creating the thread and recording it. The
         * reader's first action is to take this lock, so it cannot push a
         * DISCONNECT (and get its slot released) before `reader` is set. */
        pthread_mutex_lock(&srv->lock);
        if (pthread_create(&th, NULL, reader_thread, ra) == 0) {
            srv->clients[slot].reader = th;
            srv->clients[slot].has_reader = true;
            pthread_mutex_unlock(&srv->lock);
            return true;
        }
        pthread_mutex_unlock(&srv->lock);
        free(ra);
    }
    /* No reader thread: act as if the client hung up at once. The engine
     * cleans up the slot as for any disconnect (and won't try to join). */
    fprintf(stderr, "could not start reader for slot %d\n", slot);
    Event bye = {.type = EV_DISCONNECT, .conn = (uint32_t)slot};
    queue_push(&srv->queue, &bye);
    return true;
}

int main(int argc, char **argv) {
    uint16_t port = (argc > 1) ? (uint16_t)atoi(argv[1]) : 9000;
    const char *csv_path = (argc > 2) ? argv[2] : "trades.csv";

    /* Ctrl-C (SIGINT) and `kill` (SIGTERM) -> set g_stop. No SA_RESTART,
     * so a blocking poll() returns early with EINTR. */
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    signal(SIGPIPE, SIG_IGN); /* a dead client must not kill the exchange */

    FILE *csv = fopen(csv_path, "w");
    if (csv == NULL) {
        perror(csv_path);
        return 1;
    }
    int lfd = tcp_listen(port);
    if (lfd < 0) {
        fclose(csv);
        return 1;
    }

    static Server srv; /* static: big struct, keep it off the stack */
    queue_init(&srv.queue, QUEUE_CAPACITY, sizeof(Event));
    engine_init(&srv.engine, server_send, &srv, csv, stdout);
    pthread_mutex_init(&srv.lock, NULL);
    pthread_cond_init(&srv.all_gone, NULL);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        srv.clients[i].fd = -1;
    }

    pthread_t engine_th, md_th;
    pthread_create(&engine_th, NULL, engine_thread, &srv);
    pthread_create(&md_th, NULL, market_data_thread, &srv);
    printf("exchange listening on port %u, trades -> %s (Ctrl-C to stop)\n",
           (unsigned)tcp_local_port(lfd), csv_path);
    fflush(stdout);

    /* Accept loop. poll() with a timeout so we re-check g_stop regularly. */
    while (!atomic_load(&g_stop)) {
        struct pollfd pfd = {.fd = lfd, .events = POLLIN};
        int r = poll(&pfd, 1, 200);
        if (r <= 0) {
            continue; /* timeout, or EINTR from Ctrl-C: loop re-checks g_stop */
        }
        int cfd = tcp_accept(lfd);
        if (cfd < 0) {
            continue;
        }
        if (!add_client(&srv, cfd)) {
            fprintf(stderr, "too many clients, refusing connection\n");
            close(cfd);
        }
    }

    /* ---- clean shutdown ---- */
    printf("\nshutting down...\n");
    fflush(stdout);
    close(lfd);                 /* 1. no new clients */
    pthread_join(md_th, NULL);  /* 2. no more ticks */

    pthread_mutex_lock(&srv.lock);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (srv.clients[i].in_use) {
            shutdown(srv.clients[i].fd, SHUT_RDWR); /* 3. wake each reader */
        }
    }
    while (srv.active > 0) {    /* 4. engine processes every disconnect */
        pthread_cond_wait(&srv.all_gone, &srv.lock);
    }
    pthread_mutex_unlock(&srv.lock);

    queue_close(&srv.queue);    /* 5. engine drains the rest and stops */
    pthread_join(engine_th, NULL);

    printf("%llu trade(s) written to %s\n",
           (unsigned long long)srv.engine.trade_seq, csv_path);
    engine_destroy(&srv.engine); /* 6. free everything */
    queue_destroy(&srv.queue);
    pthread_cond_destroy(&srv.all_gone);
    pthread_mutex_destroy(&srv.lock);
    fclose(csv);
    printf("shutdown complete\n");
    return 0;
}
