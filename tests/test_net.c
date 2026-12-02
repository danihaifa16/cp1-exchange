/* test_net.c — public tests for send_all / recv_all / send_msg / recv_msg.
 *
 * No network needed: socketpair() gives two connected sockets in one process.
 * A helper thread then does what TCP is allowed to do to you — deliver a
 * message one byte at a time. */
#include "cp1_test.h"
#include "exchange/net.h"

#include <pthread.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    int            fd;
    const uint8_t *buf;
    size_t         len;
    int            close_after; /* close fd when done, to simulate a peer that leaves */
} Dribble;

static void *dribble(void *arg)
{
    Dribble        *d  = arg;
    struct timespec ms = {0, 1000000};
    for (size_t i = 0; i < d->len; i++) {
        if (write(d->fd, d->buf + i, 1) != 1) break;
        nanosleep(&ms, NULL);
    }
    if (d->close_after) close(d->fd);
    return NULL;
}

static Message sample(uint32_t id)
{
    Message m;
    memset(&m, 0, sizeof m);
    m.type  = MSG_FILL;
    m.side  = SIDE_SELL;
    m.id    = id;
    m.qty   = 25;
    m.price = 10001;
    m.qty2  = 75;
    strcpy(m.symbol, "ACME");
    return m;
}

static void test_reassembles_one_byte_at_a_time(void)
{
    int sv[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    Message sent = sample(42);
    uint8_t wire[MSG_SIZE];
    CHECK(msg_encode(&sent, wire) == 0);

    Dribble   d = {sv[1], wire, MSG_SIZE, 0};
    pthread_t t;
    pthread_create(&t, NULL, dribble, &d);

    Message got;
    memset(&got, 0, sizeof got);
    CHECK(recv_msg(sv[0], &got) == 1);
    pthread_join(t, NULL);
    CHECK(got.type == MSG_FILL && got.id == 42 && got.qty == 25 && got.qty2 == 75);
    CHECK(strcmp(got.symbol, "ACME") == 0);
    close(sv[0]);
    close(sv[1]);
}

static void test_clean_close_returns_0(void)
{
    int sv[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    close(sv[1]);
    Message got;
    CHECK(recv_msg(sv[0], &got) == 0);
    close(sv[0]);
}

static void test_close_mid_message_is_an_error(void)
{
    int sv[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    Message sent = sample(1);
    uint8_t wire[MSG_SIZE];
    msg_encode(&sent, wire);

    Dribble   d = {sv[1], wire, 10, 1}; /* 10 bytes of 32, then hang up */
    pthread_t t;
    pthread_create(&t, NULL, dribble, &d);
    Message got;
    CHECK(recv_msg(sv[0], &got) == -1);
    pthread_join(t, NULL);
    close(sv[0]);
}

static void test_many_messages_in_order(void)
{
    int sv[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    for (uint32_t i = 0; i < 200; i++) {
        Message m = sample(i);
        CHECK(send_msg(sv[1], &m) == 0);
    }
    for (uint32_t i = 0; i < 200; i++) {
        Message got;
        int     r = recv_msg(sv[0], &got);
        CHECK(r == 1);
        if (r != 1 || got.id != i) {
            CHECK(got.id == i);
            break;
        }
    }
    close(sv[0]);
    close(sv[1]);
}

static void test_send_rejects_unencodable(void)
{
    int sv[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    Message m = sample(1);
    m.type    = (MsgType)'?';
    CHECK(send_msg(sv[1], &m) == -1);
    close(sv[0]);
    close(sv[1]);
}

int main(void)
{
    alarm(10); /* a recv that never returns is a failure, not a hang */
    test_reassembles_one_byte_at_a_time();
    test_clean_close_returns_0();
    test_close_mid_message_is_an_error();
    test_many_messages_in_order();
    test_send_rejects_unencodable();
    return CP1_TEST_REPORT();
}
