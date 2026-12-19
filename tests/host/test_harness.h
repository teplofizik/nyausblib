/*
 * Tiny single-TU test harness shared by host test executables.
 */
#ifndef TEST_HARNESS_H
#define TEST_HARNESS_H

#include <stdio.h>
#include <string.h>

static int g_failures;
static const char *g_current_test = "";

#define CHECK(cond)                                                           \
    do {                                                                      \
        if (!(cond)) {                                                        \
            printf("  FAIL %s:%d: %s\n", g_current_test, __LINE__, #cond);    \
            g_failures++;                                                     \
        }                                                                     \
    } while (0)

static void check_eq_impl(long expected, long actual, const char *expr,
                          int line)
{
    if (expected != actual) {
        printf("  FAIL %s:%d: %s (expected %ld, got %ld)\n", g_current_test,
               line, expr, expected, actual);
        g_failures++;
    }
}

#define CHECK_EQ(expected, actual)                                            \
    check_eq_impl((long)(expected), (long)(actual), #actual, __LINE__)

static void check_mem_impl(const void *expected, const void *actual,
                           unsigned long len, int line)
{
    if (len > 0u && memcmp(expected, actual, (size_t)len) != 0) {
        printf("  FAIL %s:%d: memory differs (%lu bytes)\n", g_current_test,
               line, len);
        g_failures++;
    }
}

#define CHECK_MEM(expected, actual, len)                                      \
    check_mem_impl((expected), (actual), (unsigned long)(len), __LINE__)

#define RUN_TEST(fn)                                                          \
    do {                                                                      \
        int before_ = g_failures;                                             \
        g_current_test = #fn;                                                 \
        fn();                                                                 \
        printf("%s %s\n", (g_failures == before_) ? "PASS" : "FAIL", #fn);    \
    } while (0)

#endif /* TEST_HARNESS_H */
