/* The few lines of test harness every test program shares. */
#ifndef TESTKIT_H
#define TESTKIT_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int tk_checks, tk_failed;

#define CHECK(cond)                                                                  \
    do {                                                                             \
        tk_checks++;                                                                 \
        if (!(cond)) {                                                               \
            tk_failed++;                                                             \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                 \
        }                                                                            \
    } while (0)

#define CHECK_EQ(a, b)                                                               \
    do {                                                                             \
        long long tk_a = (long long)(a), tk_b = (long long)(b);                      \
        tk_checks++;                                                                 \
        if (tk_a != tk_b) {                                                          \
            tk_failed++;                                                             \
            printf("  FAIL %s:%d: %s is %lld, expected %s = %lld\n", __FILE__,       \
                   __LINE__, #a, tk_a, #b, tk_b);                                    \
        }                                                                            \
    } while (0)

#define CHECK_MEM(a, b, n)                                                           \
    do {                                                                             \
        tk_checks++;                                                                 \
        if (memcmp((a), (b), (n)) != 0) {                                            \
            tk_failed++;                                                             \
            printf("  FAIL %s:%d: %s differs from %s\n", __FILE__, __LINE__, #a, #b);\
        }                                                                            \
    } while (0)

/* TEST_ONLY=text in the environment runs only the tests whose name has it. */
#define RUN(fn)                                                                      \
    do {                                                                             \
        int tk_before = tk_failed;                                                   \
        const char *tk_only = getenv("TEST_ONLY");                                   \
        if (tk_only && !strstr(#fn, tk_only))                                        \
            break;                                                                   \
        fn();                                                                        \
        printf("%s %s\n", tk_failed == tk_before ? "ok  " : "FAIL", #fn);            \
        fflush(stdout);                                                              \
    } while (0)

static inline int tk_finish(const char *name)
{
    printf("%s: %d checks, %d failed\n", name, tk_checks, tk_failed);
    return tk_failed ? 1 : 0;
}

/* "0a1b..." into bytes; with reversed set, the last pair lands first (for
 * values a document prints most significant byte first). */
static inline size_t tk_hex(const char *text, uint8_t *out, size_t cap, int reversed)
{
    size_t n = strlen(text) / 2;

    if (n > cap)
        n = cap;
    for (size_t i = 0; i < n; i++) {
        unsigned v = 0;

        sscanf(text + 2 * i, "%2x", &v);
        out[reversed ? n - 1 - i : i] = (uint8_t)v;
    }
    return n;
}

#endif
