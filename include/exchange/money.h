/*
 * money.h - prices and money as integers, never doubles.
 *
 * Prices on the wire are unsigned 32-bit ticks (1 tick = 1 cent).
 * Cash, positions and P&L can go negative and can exceed 32 bits
 * (qty * price overflows 32 bits at about $43 million), so they are
 * signed 64-bit ticks. Always cast to int64_t BEFORE multiplying.
 */
#ifndef EXCHANGE_MONEY_H
#define EXCHANGE_MONEY_H

#include <stddef.h>
#include <stdint.h>
#include "exchange/types.h"

/* Parse "100", "100.0" or "100.01" into ticks (10000, 10000, 10001).
 * Returns 0 on success, -1 if malformed, negative, more than 2 decimals,
 * or too large for a Price. No floating point involved. */
int parse_price(const char *text, Price *out);

/* Format signed ticks as "-18002.40" / "3.00" into buf. Returns buf. */
char *format_money(int64_t ticks, char *buf, size_t size);

/* Milliseconds since 1970 (wall clock), for trades.csv `time_ms`. */
int64_t now_ms(void);

#endif /* EXCHANGE_MONEY_H */
