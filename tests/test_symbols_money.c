/* Tests for money.c (integer prices, money printing) and symbols.c (S2). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "exchange/money.h"
#include "symbols.h"
#include "test.h"

static void test_parse_price(void) {
    Price p = 0;
    CHECK_EQ(parse_price("100.01", &p), 0); CHECK_EQ(p, 10001);
    CHECK_EQ(parse_price("100", &p), 0);    CHECK_EQ(p, 10000);
    CHECK_EQ(parse_price("100.5", &p), 0);  CHECK_EQ(p, 10050);
    CHECK_EQ(parse_price("0.07", &p), 0);   CHECK_EQ(p, 7);
    CHECK_EQ(parse_price("50.", &p), 0);    CHECK_EQ(p, 5000);
    CHECK_EQ(parse_price("1.005", &p), -1); /* finer than a tick */
    CHECK_EQ(parse_price("-1", &p), -1);
    CHECK_EQ(parse_price("", &p), -1);
    CHECK_EQ(parse_price(".5", &p), -1);
    CHECK_EQ(parse_price("12a", &p), -1);
    CHECK_EQ(parse_price("42949672.95", &p), 0); /* UINT32_MAX ticks */
    CHECK(p == 4294967295u);
    CHECK_EQ(parse_price("42949672.96", &p), -1);
    CHECK_EQ(parse_price("99999999999", &p), -1);
}

static void test_format_money(void) {
    char b[32];
    CHECK(strcmp(format_money(-1800240, b, sizeof b), "-18002.40") == 0); /* handout eod example */
    CHECK(strcmp(format_money(300, b, sizeof b), "3.00") == 0);
    CHECK(strcmp(format_money(0, b, sizeof b), "0.00") == 0);
    CHECK(strcmp(format_money(-5, b, sizeof b), "-0.05") == 0);
    CHECK(strcmp(format_money(10003, b, sizeof b), "100.03") == 0);
    CHECK(strcmp(format_money(INT64_MIN, b, sizeof b), "-92233720368547758.08") == 0);
    /* 180 shares * $100.03 = more than fits in 32 bits? no, but 1e6 * 10000 does: */
    int64_t big = (int64_t)1000000 * (int64_t)10000;
    CHECK(strcmp(format_money(big, b, sizeof b), "100000000.00") == 0);
}

static void test_parse_line(void) {
    SymbolSpec s;
    CHECK_EQ(symbols_parse_line("ACME   100.00\n", &s), 1);
    CHECK(strcmp(s.name, "ACME") == 0);
    CHECK_EQ(s.ref, 10000);
    CHECK_EQ(symbols_parse_line("IBEX 50.00 # comment", &s), 1);
    CHECK_EQ(s.ref, 5000);
    CHECK_EQ(symbols_parse_line("NOREF", &s), 1);
    CHECK_EQ(s.ref, 0);
    CHECK_EQ(symbols_parse_line("ABCDEFGH 1", &s), 1); /* 8 chars is fine */
    CHECK_EQ(symbols_parse_line("# symbol reference price", &s), 0);
    CHECK_EQ(symbols_parse_line("   \t\n", &s), 0);
    CHECK_EQ(symbols_parse_line("ABCDEFGHI 1", &s), -1); /* 9 chars */
    CHECK_EQ(symbols_parse_line("acme 1", &s), -1);
    CHECK_EQ(symbols_parse_line("ACME abc", &s), -1);
    CHECK_EQ(symbols_parse_line("ACME 0", &s), -1);
    CHECK_EQ(symbols_parse_line("ACME 1 2", &s), -1);
}

/* Write `text` to a temp file and load it. */
static int load_text(const char *text, SymbolSpec *out, int max, char *err) {
    char path[] = "/tmp/cp1_symbols_XXXXXX";
    int fd = mkstemp(path);
    FILE *f = fdopen(fd, "w");
    fputs(text, f);
    fclose(f);
    int n = symbols_load(path, out, max, err, 128);
    unlink(path);
    return n;
}

static void test_load(void) {
    SymbolSpec s[MAX_SYMBOLS];
    char err[128];
    CHECK_EQ(load_text("# symbol reference price\nACME 100.00\nIBEX 50.00\n\nSAN\n", s, MAX_SYMBOLS, err), 3);
    CHECK(strcmp(s[2].name, "SAN") == 0);
    CHECK_EQ(load_text("ACME 1\nACME 2\n", s, MAX_SYMBOLS, err), -1);
    CHECK(strstr(err, "duplicate") != NULL);
    CHECK_EQ(load_text("A\nB\nC\n", s, 2, err), -1);
    CHECK_EQ(load_text("# nothing\n", s, MAX_SYMBOLS, err), -1);
    CHECK_EQ(load_text("ACME\nbad line here\n", s, MAX_SYMBOLS, err), -1);
    CHECK(strstr(err, ":2:") != NULL);
    CHECK_EQ(symbols_load("/nonexistent/file", s, MAX_SYMBOLS, err, sizeof err), -1);
}

int main(void) {
    RUN(test_parse_price);
    RUN(test_format_money);
    RUN(test_parse_line);
    RUN(test_load);
    return TEST_SUMMARY();
}
