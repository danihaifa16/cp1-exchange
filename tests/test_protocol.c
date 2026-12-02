/* test_protocol.c — public tests for msg_encode / msg_decode.
 * If these pass, your bot can talk to every other group's exchange. */
#include "cp1_test.h"
#include "exchange/protocol.h"

#include <string.h>

static void test_new_order_exact_bytes(void)
{
    Message m;
    memset(&m, 0, sizeof m);
    m.type  = MSG_NEW_ORDER;
    m.side  = SIDE_BUY;
    m.flags = ORDER_IOC;
    m.id    = 0x01020304;
    strcpy(m.symbol, "ACME");
    m.qty   = 100;
    m.price = 15025; /* $150.25 = 0x00003AB1 */

    const uint8_t expected[MSG_SIZE] = {
        'N', 'B', 0x01, 0x00,                    /* type, side, flags, reserved */
        0x01, 0x02, 0x03, 0x04,                  /* id, big-endian */
        'A', 'C', 'M', 'E', 0, 0, 0, 0,          /* symbol, NUL-padded */
        0x00, 0x00, 0x00, 0x64,                  /* qty = 100 */
        0x00, 0x00, 0x3A, 0xB1,                  /* price = 15025 */
        0, 0, 0, 0, 0, 0, 0, 0,                  /* qty2, price2 */
    };
    uint8_t out[MSG_SIZE];
    memset(out, 0xEE, sizeof out); /* garbage: encode must overwrite every byte */
    CHECK(msg_encode(&m, out) == 0);
    CHECK(memcmp(out, expected, MSG_SIZE) == 0);
}

static void test_quote_uses_second_pair(void)
{
    Message m;
    memset(&m, 0, sizeof m);
    m.type   = MSG_QUOTE;
    m.id     = 7;
    strcpy(m.symbol, "IBEX35");
    m.qty    = 300;   /* bid size */
    m.price  = 9950;  /* bid */
    m.qty2   = 0x0A0B0C0D;
    m.price2 = 10050; /* ask */

    uint8_t out[MSG_SIZE];
    CHECK(msg_encode(&m, out) == 0);
    CHECK(out[0] == 'Q');
    CHECK(out[24] == 0x0A && out[25] == 0x0B && out[26] == 0x0C && out[27] == 0x0D);
    CHECK(out[28] == 0x00 && out[29] == 0x00 && out[30] == 0x27 && out[31] == 0x42);
}

static void test_round_trip_every_type(void)
{
    const MsgType types[] = {MSG_LOGIN, MSG_NEW_ORDER, MSG_CANCEL, MSG_ACK, MSG_REJECT,
                             MSG_FILL, MSG_CANCELLED, MSG_SUBSCRIBE, MSG_TRADE, MSG_QUOTE};
    for (size_t i = 0; i < sizeof types / sizeof types[0]; i++) {
        Message in;
        memset(&in, 0, sizeof in);
        in.type   = types[i];
        in.side   = SIDE_SELL;
        in.flags  = REJ_PRICE_BAND;
        in.id     = 4000000000u; /* does not fit in a signed int */
        strcpy(in.symbol, "XYZ");
        in.qty    = 1;
        in.price  = 2;
        in.qty2   = 3;
        in.price2 = 0xFFFFFFFFu;

        uint8_t wire[MSG_SIZE];
        Message out;
        memset(&out, 0x55, sizeof out);
        CHECK(msg_encode(&in, wire) == 0);
        CHECK(msg_decode(wire, &out) == 0);
        CHECK(out.type == in.type);
        CHECK(out.side == in.side && out.flags == in.flags);
        CHECK(out.id == in.id);
        CHECK(strcmp(out.symbol, "XYZ") == 0);
        CHECK(out.qty == 1 && out.price == 2 && out.qty2 == 3 && out.price2 == 0xFFFFFFFFu);
    }
}

static void test_full_length_symbol(void)
{
    uint8_t wire[MSG_SIZE] = {'T', 'S', 0, 0, 0, 0, 0, 1, 'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H'};
    Message m;
    memset(&m, 'Z', sizeof m); /* no lucky NUL left over */
    CHECK(msg_decode(wire, &m) == 0);
    CHECK(strcmp(m.symbol, "ABCDEFGH") == 0);
    CHECK(m.id == 1);

    uint8_t again[MSG_SIZE];
    CHECK(msg_encode(&m, again) == 0);
    CHECK(memcmp(again, wire, MSG_SIZE) == 0);
}

static void test_rejects_bad_input(void)
{
    Message m;
    memset(&m, 0, sizeof m);
    uint8_t wire[MSG_SIZE];

    m.type = (MsgType)'?';
    CHECK(msg_encode(&m, wire) == -1);

    m.type = MSG_NEW_ORDER;
    memset(m.symbol, 'A', sizeof m.symbol); /* 9 chars, no terminator */
    CHECK(msg_encode(&m, wire) == -1);

    memset(wire, 0, sizeof wire);
    wire[0] = 'Z';
    CHECK(msg_decode(wire, &m) == -1);
    wire[0] = 0;
    CHECK(msg_decode(wire, &m) == -1);
}

int main(void)
{
    test_new_order_exact_bytes();
    test_quote_uses_second_pair();
    test_round_trip_every_type();
    test_full_length_symbol();
    test_rejects_bad_input();
    return CP1_TEST_REPORT();
}
