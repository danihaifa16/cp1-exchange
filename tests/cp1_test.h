/* cp1_test.h — a 20-line test harness, the same one as in the homeworks.
 * Add your own tests in new files; register them in CMakeLists.txt. */
#ifndef CP1_TEST_H
#define CP1_TEST_H

#include <stdio.h>

static int cp1_test_failures = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            ++cp1_test_failures;                                               \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
        }                                                                      \
    } while (0)

#define CP1_TEST_REPORT()                                                      \
    (cp1_test_failures == 0                                                    \
         ? (fprintf(stderr, "all checks passed\n"), 0)                         \
         : (fprintf(stderr, "%d check(s) failed\n", cp1_test_failures), 1))

#endif /* CP1_TEST_H */
