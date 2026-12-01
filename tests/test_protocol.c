/* Tests for protocol.c: byte order, exact layout, round trips, edge cases. */
#include <string.h>

#include "protocol.h"
#include "test.h"

/* put_u32 must write the most significant byte first. */
static void test_put_u32_is_big_endian(void) {
    uint8_t b[4];
    put_u32(b, 0x11223344u);
    CHECK_EQ(b[0], 0x11);
    CHECK_EQ(b[1], 0x22);
    CHECK_EQ(b[2], 0x33);
    CHECK_EQ(b[3], 0x44);
    CHECK_EQ(get_u32(b), 0x11223344u);
}

/* Same for 64 bits, including the very top bit (sign problems show up here). */
static void test_put_u64_is_big_endian(void) {
    uint8_t b[8];
    put_u64(b, 0x8102030405060708ull);
    const uint8_t want[8] = {0x81, 2, 3, 4, 5, 6, 7, 8};
    CHECK(memcmp(b, want, 8) == 0);
    CHECK(get_u64(b) == 0x8102030405060708ull);
}

/* Bytes >= 0x80 must not be sign-extended when reading back. */
static void test_high_bytes(void) {
    uint8_t b[8];
    put_u32(b, 0xFFFFFFFFu);
    CHECK(get_u32(b) == 0xFFFFFFFFu);
    put_u64(b, UINT64_MAX);
    CHECK(get_u64(b) == UINT64_MAX);
}

/* Encode a full message and compare every one of the 32 bytes. */
static void test_exact_layout(void) {
    Message m = {0};
    m.type = MSG_NEW_ORDER;
    m.side = SIDE_SELL;
    m.flags = ORDER_IOC;
    m.reason = 0;
    strcpy(m.symbol, "AAPL");
    m.order_id = 0x0102030405060708ull;
    m.price = 10050;     /* 0x00002742 */
    m.qty = 300;         /* 0x0000012C */
    m.aux = 0xA1B2C3D4u;

    uint8_t out[MSG_SIZE];
    msg_encode(&m, out);

    const uint8_t want[MSG_SIZE] = {
        1, 1, 1, 0,                         /* type side flags reason */
        'A', 'A', 'P', 'L', 0, 0, 0, 0,     /* symbol */
        1, 2, 3, 4, 5, 6, 7, 8,             /* order_id */
        0x00, 0x00, 0x27, 0x42,             /* price */
        0x00, 0x00, 0x01, 0x2C,             /* qty */
        0xA1, 0xB2, 0xC3, 0xD4,             /* aux */
    };
    CHECK(memcmp(out, want, MSG_SIZE) == 0);
}

/* decode(encode(m)) must give back m, for every message type. */
static void test_round_trip(void) {
    for (uint8_t t = MSG_NEW_ORDER; t <= MSG_BOOK; t++) {
        Message m = {0}, back;
        m.type = t;
        m.side = SIDE_BUY;
        m.reason = REJECT_UNKNOWN_ORDER;
        strcpy(m.symbol, "MSFT");
        m.order_id = 42 + t;
        m.price = 1 + t;
        m.qty = 1000u * t;
        m.aux = 7;
        uint8_t wire[MSG_SIZE];
        msg_encode(&m, wire);
        CHECK_EQ(msg_decode(wire, &back), 0);
        CHECK_EQ(back.type, m.type);
        CHECK_EQ(back.side, m.side);
        CHECK_EQ(back.reason, m.reason);
        CHECK(strcmp(back.symbol, "MSFT") == 0);
        CHECK(back.order_id == m.order_id);
        CHECK_EQ(back.price, m.price);
        CHECK_EQ(back.qty, m.qty);
        CHECK_EQ(back.aux, m.aux);
    }
}

/* An 8-character symbol fills the field with no '\0' on the wire;
 * decode must still produce a terminated string. */
static void test_full_width_symbol(void) {
    Message m = {0}, back;
    m.type = MSG_ACK;
    strcpy(m.symbol, "ABCDEFGH");
    uint8_t wire[MSG_SIZE];
    msg_encode(&m, wire);
    CHECK(memcmp(wire + OFF_SYMBOL, "ABCDEFGH", 8) == 0);
    msg_decode(wire, &back);
    CHECK(strcmp(back.symbol, "ABCDEFGH") == 0);
    CHECK_EQ(back.symbol[SYMBOL_LEN], '\0');
}

/* Garbage after the '\0' in the input struct must not leak onto the wire. */
static void test_symbol_padding_is_zero(void) {
    Message m;
    memset(&m, 0x5A, sizeof m); /* fill with junk first */
    m.type = MSG_ACK;
    strcpy(m.symbol, "AB");     /* 'A' 'B' '\0' then junk */
    uint8_t wire[MSG_SIZE];
    msg_encode(&m, wire);
    for (int i = 2; i < SYMBOL_LEN; i++) {
        CHECK_EQ(wire[OFF_SYMBOL + i], 0);
    }
}

/* Unknown type bytes are reported as errors. */
static void test_unknown_type(void) {
    uint8_t wire[MSG_SIZE] = {0};
    Message m;
    wire[0] = 0;
    CHECK_EQ(msg_decode(wire, &m), -1);
    wire[0] = 99;
    CHECK_EQ(msg_decode(wire, &m), -1);
    CHECK_EQ(m.type, 99); /* fields are still filled in */
    CHECK(strcmp(msg_type_name(99), "?") == 0);
    CHECK(strcmp(msg_type_name(MSG_FILL), "FILL") == 0);
}

int main(void) {
    RUN(test_put_u32_is_big_endian);
    RUN(test_put_u64_is_big_endian);
    RUN(test_high_bytes);
    RUN(test_exact_layout);
    RUN(test_round_trip);
    RUN(test_full_width_symbol);
    RUN(test_symbol_padding_is_zero);
    RUN(test_unknown_type);
    return TEST_SUMMARY();
}
