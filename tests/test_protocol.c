/* Tests for protocol.c against the handout's section 5 layout. */
#include <string.h>

#include "protocol.h"
#include "test.h"

/* put_u32 writes the most significant byte first, get_u32 reads it back. */
static void test_u32_big_endian(void) {
    uint8_t b[4];
    put_u32(b, 0x11223344u);
    CHECK_EQ(b[0], 0x11);
    CHECK_EQ(b[1], 0x22);
    CHECK_EQ(b[2], 0x33);
    CHECK_EQ(b[3], 0x44);
    CHECK(get_u32(b) == 0x11223344u);
    put_u32(b, 0xFFFFFFFFu); /* bytes >= 0x80 must not be sign-extended */
    CHECK(get_u32(b) == 0xFFFFFFFFu);
}

/* The handout pitfall: 10001 memcpy'd on a little-endian Mac reads as 287768576. */
static void test_handout_pitfall_value(void) {
    uint8_t b[4];
    put_u32(b, 10001);
    const uint8_t want[4] = {0x00, 0x00, 0x27, 0x11};
    CHECK(memcmp(b, want, 4) == 0);
    uint32_t wrong;
    memcpy(&wrong, b, 4); /* what you get WITHOUT shifts on a Mac */
    CHECK(wrong == 287768576u);
}

/* NEW_ORDER BUY 180 ACME @ 100.03 IOC, id 7: every byte checked. */
static void test_exact_layout_new_order(void) {
    Message m = {0};
    m.type = MSG_NEW_ORDER;
    m.side = SIDE_BUY;
    m.flags = ORDER_IOC;
    m.reserved = 0x77; /* must NOT reach the wire */
    m.id = 7;
    strcpy(m.symbol, "ACME");
    m.qty = 180;
    m.price = 10003;
    uint8_t out[MSG_SIZE];
    msg_encode(&m, out);
    const uint8_t want[MSG_SIZE] = {
        'N', 'B', 0x01, 0x00,           /* type side flags reserved */
        0, 0, 0, 7,                     /* id */
        'A', 'C', 'M', 'E', 0, 0, 0, 0, /* symbol */
        0, 0, 0, 180,                   /* qty */
        0, 0, 0x27, 0x13,               /* price 10003 */
        0, 0, 0, 0,                     /* qty2 */
        0, 0, 0, 0,                     /* price2 */
    };
    CHECK(memcmp(out, want, MSG_SIZE) == 0);
}

/* QUOTE uses all four numeric fields. */
static void test_exact_layout_quote(void) {
    Message m = {0};
    m.type = MSG_QUOTE;
    m.id = 0x01020304;
    strcpy(m.symbol, "IBEX");
    m.qty = 300;
    m.price = 9999;
    m.qty2 = 100;
    m.price2 = 10001;
    uint8_t out[MSG_SIZE];
    msg_encode(&m, out);
    CHECK_EQ(out[0], 'Q');
    CHECK_EQ(out[1], 0);
    CHECK(get_u32(out + 4) == 0x01020304u);
    CHECK_EQ(out[4], 1);
    CHECK(get_u32(out + 16) == 300);
    CHECK(get_u32(out + 20) == 9999);
    CHECK(get_u32(out + 24) == 100);
    CHECK(get_u32(out + 28) == 10001);
}

/* decode(encode(m)) == m for every message type. */
static void test_round_trip_all_types(void) {
    const uint8_t types[] = {'L', 'N', 'C', 'A', 'R', 'F', 'X', 'S', 'T', 'Q'};
    for (size_t i = 0; i < sizeof types; i++) {
        Message m = {0}, back;
        m.type = types[i];
        m.side = SIDE_SELL;
        m.flags = REJ_PRICE_BAND;
        m.id = 4000000000u;
        strcpy(m.symbol, "ab12");
        m.qty = 1u + (uint32_t)i;
        m.price = 2u + (uint32_t)i;
        m.qty2 = 3u + (uint32_t)i;
        m.price2 = 4000000001u;
        uint8_t wire[MSG_SIZE];
        msg_encode(&m, wire);
        CHECK_EQ(msg_decode(wire, &back), 0);
        CHECK_EQ(back.type, m.type);
        CHECK_EQ(back.side, m.side);
        CHECK_EQ(back.flags, m.flags);
        CHECK_EQ(back.reserved, 0);
        CHECK(back.id == m.id);
        CHECK(strcmp(back.symbol, "ab12") == 0);
        CHECK(back.qty == m.qty);
        CHECK(back.price == m.price);
        CHECK(back.qty2 == m.qty2);
        CHECK(back.price2 == m.price2);
    }
}

/* An 8-character symbol uses all 8 bytes with no terminator on the wire. */
static void test_full_width_symbol(void) {
    Message m = {0}, back;
    m.type = MSG_LOGIN;
    strcpy(m.symbol, "ABCDEFGH");
    uint8_t wire[MSG_SIZE];
    msg_encode(&m, wire);
    CHECK(memcmp(wire + OFF_SYMBOL, "ABCDEFGH", 8) == 0);
    CHECK_EQ(wire[OFF_QTY], 0); /* did not spill into qty */
    msg_decode(wire, &back);
    CHECK(strcmp(back.symbol, "ABCDEFGH") == 0);
}

/* Junk after the '\0' in the struct must not leak onto the wire. */
static void test_symbol_zero_padding(void) {
    Message m;
    memset(&m, 0x5A, sizeof m);
    m.type = MSG_LOGIN;
    strcpy(m.symbol, "AB");
    uint8_t wire[MSG_SIZE];
    msg_encode(&m, wire);
    for (int i = 2; i < SYMBOL_LEN; i++) {
        CHECK_EQ(wire[OFF_SYMBOL + i], 0);
    }
    CHECK_EQ(wire[OFF_RESERVED], 0);
}

/* Unknown letters are reported, lower-case letters are not types. */
static void test_unknown_type(void) {
    uint8_t wire[MSG_SIZE] = {0};
    Message m;
    CHECK_EQ(msg_decode(wire, &m), -1); /* type 0 */
    wire[0] = 'n';
    CHECK_EQ(msg_decode(wire, &m), -1);
    wire[0] = 'Z';
    CHECK_EQ(msg_decode(wire, &m), -1);
    CHECK_EQ(m.type, 'Z');
    CHECK(strcmp(msg_type_name('Z'), "?") == 0);
    CHECK(strcmp(msg_type_name('X'), "CANCELLED") == 0);
}

int main(void) {
    RUN(test_u32_big_endian);
    RUN(test_handout_pitfall_value);
    RUN(test_exact_layout_new_order);
    RUN(test_exact_layout_quote);
    RUN(test_round_trip_all_types);
    RUN(test_full_width_symbol);
    RUN(test_symbol_zero_padding);
    RUN(test_unknown_type);
    return TEST_SUMMARY();
}
