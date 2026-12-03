/* Tiny test harness: no dependencies, prints failures with file:line. */
#ifndef MINITEST_H
#define MINITEST_H

#include <math.h>
#include <stdio.h>
#include <string.h>

static int mt_failures, mt_checks, mt_tests;
static const char *mt_current;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        mt_checks++;                                                                   \
        if (!(cond)) {                                                                 \
            mt_failures++;                                                             \
            fprintf(stderr, "  FAIL %s:%d [%s]: %s\n", __FILE__, __LINE__, mt_current, \
                    #cond);                                                            \
        }                                                                              \
    } while (0)

#define CHECK_EQ_INT(a, b)                                                                  \
    do {                                                                                    \
        long long _a = (long long)(a), _b = (long long)(b);                                 \
        mt_checks++;                                                                        \
        if (_a != _b) {                                                                     \
            mt_failures++;                                                                  \
            fprintf(stderr, "  FAIL %s:%d [%s]: %s == %s (%lld vs %lld)\n", __FILE__,       \
                    __LINE__, mt_current, #a, #b, _a, _b);                                  \
        }                                                                                   \
    } while (0)

#define CHECK_NEAR(a, b, tol)                                                               \
    do {                                                                                    \
        double _a = (a), _b = (b);                                                          \
        mt_checks++;                                                                        \
        if (!(fabs(_a - _b) <= (tol))) {                                                    \
            mt_failures++;                                                                  \
            fprintf(stderr, "  FAIL %s:%d [%s]: %s ~= %s (%g vs %g)\n", __FILE__, __LINE__, \
                    mt_current, #a, #b, _a, _b);                                            \
        }                                                                                   \
    } while (0)

#define RUN_TEST(fn)        \
    do {                    \
        mt_current = #fn;   \
        mt_tests++;         \
        fn();               \
    } while (0)

#define TEST_MAIN_END(name)                                                                \
    do {                                                                                   \
        printf("%s: %d tests, %d checks, %d failures\n", name, mt_tests, mt_checks,        \
               mt_failures);                                                               \
        return mt_failures ? 1 : 0;                                                        \
    } while (0)

#endif
