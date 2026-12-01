/*
 * test.h - a tiny test framework (one header, no dependencies).
 *
 * CHECK(cond)        fails the test if cond is false, but keeps going
 * CHECK_EQ(a, b)     same, and prints both values (as long long)
 * RUN(fn)            runs one test function and prints its name
 * TEST_SUMMARY()     prints the totals; use as `return TEST_SUMMARY();`
 *
 * When the official public tests arrive (tests/cp1_test.h in HW1 style),
 * our tests can be ported to their macros; the idea is the same.
 */
#ifndef CP1_TEST_H
#define CP1_TEST_H

#include <stdio.h>

static int g_checks = 0;   /* how many CHECKs ran */
static int g_failures = 0; /* how many of them failed */

#define CHECK(cond)                                                      \
    do {                                                                 \
        g_checks++;                                                      \
        if (!(cond)) {                                                   \
            g_failures++;                                                \
            fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__,    \
                    #cond);                                              \
        }                                                                \
    } while (0)

#define CHECK_EQ(a, b)                                                   \
    do {                                                                 \
        long long _a = (long long)(a), _b = (long long)(b);              \
        g_checks++;                                                      \
        if (_a != _b) {                                                  \
            g_failures++;                                                \
            fprintf(stderr, "  FAIL %s:%d: %s == %s (%lld vs %lld)\n",   \
                    __FILE__, __LINE__, #a, #b, _a, _b);                 \
        }                                                                \
    } while (0)

#define RUN(fn)                                                          \
    do {                                                                 \
        int _before = g_failures;                                        \
        fn();                                                            \
        printf("%s %s\n", g_failures == _before ? "ok  " : "FAIL", #fn); \
    } while (0)

#define TEST_SUMMARY()                                                   \
    (printf("%d checks, %d failures\n", g_checks, g_failures),           \
     g_failures == 0 ? 0 : 1)

#endif /* CP1_TEST_H */
