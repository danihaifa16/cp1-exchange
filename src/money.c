/* money.c - integer price parsing and money formatting. */
#include "exchange/money.h"

#include <stdio.h>
#include <time.h>

/* Digit by digit: integer part, then at most two decimals, scaled to cents.
 * Each step checks for overflow before multiplying. */
int parse_price(const char *text, Price *out) {
    const char *p = text;
    uint64_t whole = 0;
    int digits = 0;
    while (*p >= '0' && *p <= '9') {
        whole = whole * 10 + (uint64_t)(*p - '0');
        if (whole > UINT32_MAX / 100) {
            return -1; /* would not fit in a Price */
        }
        p++;
        digits++;
    }
    if (digits == 0) {
        return -1; /* "", ".5", "-1", "abc" */
    }
    uint64_t cents = 0;
    if (*p == '.') {
        p++;
        int decimals = 0;
        while (*p >= '0' && *p <= '9') {
            if (decimals == 2) {
                return -1; /* "1.005": finer than a tick */
            }
            cents = cents * 10 + (uint64_t)(*p - '0');
            p++;
            decimals++;
        }
        if (decimals == 1) {
            cents *= 10; /* "1.5" means 1.50 */
        }
    }
    if (*p != '\0') {
        return -1; /* trailing junk */
    }
    uint64_t ticks = whole * 100 + cents;
    if (ticks > UINT32_MAX) {
        return -1;
    }
    *out = (Price)ticks;
    return 0;
}

/* Sign first, then the absolute value split into units and cents.
 * The absolute value is taken as unsigned so INT64_MIN cannot overflow. */
char *format_money(int64_t ticks, char *buf, size_t size) {
    uint64_t abs = ticks < 0 ? (uint64_t)0 - (uint64_t)ticks : (uint64_t)ticks;
    snprintf(buf, size, "%s%llu.%02llu", ticks < 0 ? "-" : "",
             (unsigned long long)(abs / 100), (unsigned long long)(abs % 100));
    return buf;
}

/* CLOCK_REALTIME = wall-clock time, as in the handout's 1794470405123 example. */
int64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
