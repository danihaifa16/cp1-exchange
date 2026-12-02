/* log.h — LOG("fmt", ...) prints file:line to stderr; compiled out with -DNDEBUG.
 * Session 11's 06-debug-log.c, unchanged in spirit. Yours to extend. */
#ifndef EXCHANGE_LOG_H
#define EXCHANGE_LOG_H

#ifdef NDEBUG
#define LOG(...) ((void)0)
#else
#include <stdarg.h>
#include <stdio.h>

/* One fprintf per line: POSIX locks the stream per call, so lines from
 * different threads do not interleave mid-line. */
static inline void exchange_log(const char *file, int line, const char *fmt, ...)
{
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    fprintf(stderr, "[%s:%d] %s\n", file, line, msg);
}

#define LOG(...) exchange_log(__FILE__, __LINE__, __VA_ARGS__)
#endif

#endif /* EXCHANGE_LOG_H */
