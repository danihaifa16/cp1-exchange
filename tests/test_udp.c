/* test_udp.c -- tests for UDP market-data send/receive.
 * Sends a market-data message over UDP and checks it arrives intact.
  * Also checks that a wrong-size (33-byte) datagram is ignored.
   * author: Lenard
    */
#include "cp1_test.h"
#include "exchange/udp.h"

#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>

static Message sample_trade(uint32_t seq)
{
    Message m;
    memset(&m, 0, sizeof m);
    m.type  = MSG_TRADE;
    m.id    = seq;        /* sequence number */
    m.qty   = 100;
    m.price = 15025;      /* $150.25 */
    strcpy(m.symbol, "ACME");
    return m;
}

/* Send a valid 32-byte market-data message and check it arrives intact. */
static void test_udp_round_trip(void)
{
    int sender = udp_bind(0);
    CHECK(sender >= 0);
    int receiver = udp_bind(0);
    CHECK(receiver >= 0);

    /* Find the receiver's address so we can send to it. */
    uint16_t port = tcp_local_port(receiver);
    CHECK(port != 0);
    NetAddr dest;
    CHECK(udp_resolve("127.0.0.1", port, &dest) == 0);

    /* Send a TRADE message. */
    Message sent = sample_trade(1);
    CHECK(udp_send_msg(sender, &dest, &sent) == 0);

    /* Receive it and check every field. */
    Message got;
    memset(&got, 0, sizeof got);
    NetAddr from;
    int r = udp_recv_msg(receiver, &got, &from, 0);
    CHECK(r == 1);
    CHECK(got.type  == MSG_TRADE);
    CHECK(got.id    == 1);
    CHECK(got.qty   == 100);
    CHECK(got.price == 15025);
    CHECK(strcmp(got.symbol, "ACME") == 0);

    close(sender);
    close(receiver);
}

/* A 33-byte datagram is not MSG_SIZE (32): udp_recv_msg must ignore it
 * and return 0 (not a valid message) rather than decoding garbage. */
static void test_udp_wrong_size_ignored(void)
{
    int sender = udp_bind(0);
    CHECK(sender >= 0);
    int receiver = udp_bind(0);
    CHECK(receiver >= 0);

    uint16_t port = tcp_local_port(receiver);
    CHECK(port != 0);
    NetAddr dest;
    CHECK(udp_resolve("127.0.0.1", port, &dest) == 0);

    /* Send 33 raw bytes — one more than MSG_SIZE. */
    uint8_t bad[33];
    memset(bad, 0xAB, sizeof bad);
    ssize_t s = sendto(sender, bad, sizeof bad, 0,
                       (struct sockaddr *)&dest.addr, dest.len);
    CHECK(s == 33);

    /* udp_recv_msg should return 0: wrong size, silently ignored. */
    Message got;
    memset(&got, 0, sizeof got);
    int r = udp_recv_msg(receiver, &got, NULL, 0);
    CHECK(r == 0);

    close(sender);
    close(receiver);
}

int main(void)
{
    alarm(10);
    test_udp_round_trip();
    test_udp_wrong_size_ignored();
    return CP1_TEST_REPORT();
}
