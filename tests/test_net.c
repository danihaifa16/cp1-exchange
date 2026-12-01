/* Tests for net.c: whole-message send/recv (also when bytes arrive in
 * pieces), clean vs. mid-message close, no crash on dead peer, and a real
 * TCP listen/connect/accept round trip on localhost. */
#include <pthread.h>
#include <signal.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "net.h"
#include "test.h"

/* A connected pair of local sockets: like a TCP connection, no network. */
static void make_pair(int sv[2]) {
    int r = socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
    CHECK_EQ(r, 0);
}

/* send_msg + recv_msg carry one message intact. */
static void test_msg_round_trip(void) {
    int sv[2];
    make_pair(sv);
    Message m = {0}, back;
    m.type = MSG_NEW_ORDER;
    m.side = SIDE_SELL;
    strcpy(m.symbol, "TSLA");
    m.order_id = 77;
    m.price = 25000;
    m.qty = 3;
    CHECK_EQ(send_msg(sv[0], &m), 1);
    CHECK_EQ(recv_msg(sv[1], &back), 1);
    CHECK_EQ(back.type, MSG_NEW_ORDER);
    CHECK(strcmp(back.symbol, "TSLA") == 0);
    CHECK(back.order_id == 77);
    CHECK_EQ(back.price, 25000);
    close(sv[0]);
    close(sv[1]);
}

/* Thread that writes 32 bytes slowly, a few at a time. */
static void *slow_writer(void *arg) {
    int fd = *(int *)arg;
    unsigned char buf[MSG_SIZE];
    for (int i = 0; i < MSG_SIZE; i++) {
        buf[i] = (unsigned char)i;
    }
    for (int off = 0; off < MSG_SIZE; off += 5) {
        int n = MSG_SIZE - off < 5 ? MSG_SIZE - off : 5;
        send_all(fd, buf + off, (size_t)n);
        usleep(2000);
    }
    return NULL;
}

/* recv_all must keep reading until all 32 bytes are there. */
static void test_recv_all_partial_reads(void) {
    int sv[2];
    make_pair(sv);
    pthread_t t;
    pthread_create(&t, NULL, slow_writer, &sv[0]);
    unsigned char buf[MSG_SIZE];
    CHECK_EQ(recv_all(sv[1], buf, MSG_SIZE), 1);
    pthread_join(t, NULL);
    int ok = 1;
    for (int i = 0; i < MSG_SIZE; i++) {
        if (buf[i] != i) {
            ok = 0;
        }
    }
    CHECK(ok);
    close(sv[0]);
    close(sv[1]);
}

/* Peer closes with nothing pending: clean end (0). */
static void test_clean_close(void) {
    int sv[2];
    make_pair(sv);
    close(sv[0]);
    Message m;
    CHECK_EQ(recv_msg(sv[1], &m), 0);
    close(sv[1]);
}

/* Peer closes half-way through a message: error (-1). */
static void test_close_mid_message(void) {
    int sv[2];
    make_pair(sv);
    unsigned char half[10] = {0};
    send_all(sv[0], half, sizeof half);
    close(sv[0]);
    unsigned char buf[MSG_SIZE];
    CHECK_EQ(recv_all(sv[1], buf, MSG_SIZE), -1);
    close(sv[1]);
}

/* Writing to a closed peer returns -1 instead of killing us with SIGPIPE.
 * (The programs also ignore SIGPIPE; we do the same here, like they do.) */
static void test_send_to_dead_peer(void) {
    int sv[2];
    make_pair(sv);
    close(sv[1]);
    unsigned char buf[MSG_SIZE] = {0};
    int r = 1;
    for (int i = 0; i < 100 && r == 1; i++) { /* may take a few sends to notice */
        r = send_all(sv[0], buf, MSG_SIZE);
    }
    CHECK_EQ(r, -1);
    close(sv[0]);
}

/* Server thread: accept one client and echo one message back with type ACK. */
static void *echo_server(void *arg) {
    int lfd = *(int *)arg;
    int cfd = tcp_accept(lfd);
    Message m;
    if (cfd >= 0 && recv_msg(cfd, &m) == 1) {
        m.type = MSG_ACK;
        send_msg(cfd, &m);
    }
    if (cfd >= 0) {
        close(cfd);
    }
    return NULL;
}

/* Real TCP on localhost: listen on a free port, connect, talk, disconnect. */
static void test_tcp_round_trip(void) {
    int lfd = tcp_listen(0); /* 0: the OS picks a free port */
    CHECK(lfd >= 0);
    uint16_t port = tcp_local_port(lfd);
    CHECK(port != 0);
    pthread_t t;
    pthread_create(&t, NULL, echo_server, &lfd);

    int fd = tcp_connect("localhost", port);
    CHECK(fd >= 0);
    Message m = {0}, back;
    m.type = MSG_NEW_ORDER;
    m.order_id = 123456789012ull;
    strcpy(m.symbol, "AAPL");
    CHECK_EQ(send_msg(fd, &m), 1);
    CHECK_EQ(recv_msg(fd, &back), 1);
    CHECK_EQ(back.type, MSG_ACK);
    CHECK(back.order_id == 123456789012ull);
    CHECK_EQ(recv_msg(fd, &back), 0); /* server closed: clean end */
    pthread_join(t, NULL);
    close(fd);
    close(lfd);
}

/* Connecting to a port where nobody listens fails cleanly. */
static void test_connect_refused(void) {
    int lfd = tcp_listen(0);
    uint16_t port = tcp_local_port(lfd);
    close(lfd); /* now nothing listens on `port` */
    CHECK_EQ(tcp_connect("127.0.0.1", port), -1);
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    RUN(test_msg_round_trip);
    RUN(test_recv_all_partial_reads);
    RUN(test_clean_close);
    RUN(test_close_mid_message);
    RUN(test_send_to_dead_peer);
    RUN(test_tcp_round_trip);
    RUN(test_connect_refused);
    return TEST_SUMMARY();
}
