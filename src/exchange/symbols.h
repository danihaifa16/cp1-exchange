/*
 * symbols.h - S2: the list of tradable symbols, read at start-up.
 *
 * File format (one symbol per line, '#' starts a comment):
 *   # symbol   reference price
 *   ACME       100.00
 *   IBEX       50.00
 *   NOREF
 */
#ifndef CP1_SYMBOLS_H
#define CP1_SYMBOLS_H

#include <stddef.h>
#include "exchange/types.h"

#define MAX_SYMBOLS 16

typedef struct {
    char name[SYMBOL_LEN + 1];
    Price ref; /* reference price (previous close), 0 = none */
} SymbolSpec;

/* Parse one line. Returns 1 if it held a symbol (written to *out),
 * 0 if blank or comment only, -1 if malformed. */
int symbols_parse_line(const char *line, SymbolSpec *out);

/* Read a whole file into out[0..max-1]. Returns the number of symbols,
 * or -1 on error (message in err: unreadable file, bad line, duplicate
 * symbol, too many symbols). */
int symbols_load(const char *path, SymbolSpec *out, int max, char *err, size_t err_size);

#endif /* CP1_SYMBOLS_H */
