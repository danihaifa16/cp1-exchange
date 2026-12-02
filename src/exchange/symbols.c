/* symbols.c - parse the --symbols file (S2). */
#include "symbols.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "exchange/money.h"

/* Valid symbol: 1..8 characters, each A-Z, 0-9 or '.'. */
static int valid_symbol(const char *s, size_t len) {
    if (len == 0 || len > SYMBOL_LEN) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!(isupper(c) || isdigit(c) || c == '.')) {
            return 0;
        }
    }
    return 1;
}

/* Split the line into at most two words before any '#'. */
int symbols_parse_line(const char *line, SymbolSpec *out) {
    char buf[256];
    snprintf(buf, sizeof buf, "%s", line);
    char *hash = strchr(buf, '#');
    if (hash != NULL) {
        *hash = '\0'; /* drop the comment */
    }
    char *save = NULL;
    char *name = strtok_r(buf, " \t\r\n", &save);
    if (name == NULL) {
        return 0; /* blank line */
    }
    char *price = strtok_r(NULL, " \t\r\n", &save);
    char *extra = strtok_r(NULL, " \t\r\n", &save);
    if (extra != NULL || !valid_symbol(name, strlen(name))) {
        return -1;
    }
    memset(out, 0, sizeof *out);
    memcpy(out->name, name, strlen(name));
    if (price != NULL && (parse_price(price, &out->ref) != 0 || out->ref == 0)) {
        return -1;
    }
    return 1;
}

/* Line by line; every error names the line number. */
int symbols_load(const char *path, SymbolSpec *out, int max, char *err, size_t err_size) {
    FILE *f = fopen(path, "r");
    if (f == NULL) {
        snprintf(err, err_size, "cannot open %s", path);
        return -1;
    }
    char line[256];
    int n = 0, lineno = 0;
    while (fgets(line, sizeof line, f) != NULL) {
        lineno++;
        SymbolSpec s;
        int r = symbols_parse_line(line, &s);
        if (r == 0) {
            continue;
        }
        if (r < 0) {
            snprintf(err, err_size, "%s:%d: bad line", path, lineno);
            fclose(f);
            return -1;
        }
        for (int i = 0; i < n; i++) {
            if (strcmp(out[i].name, s.name) == 0) {
                snprintf(err, err_size, "%s:%d: duplicate symbol %s", path, lineno, s.name);
                fclose(f);
                return -1;
            }
        }
        if (n == max) {
            snprintf(err, err_size, "%s:%d: more than %d symbols", path, lineno, max);
            fclose(f);
            return -1;
        }
        out[n++] = s;
    }
    fclose(f);
    if (n == 0) {
        snprintf(err, err_size, "%s: no symbols", path);
        return -1;
    }
    return n;
}
