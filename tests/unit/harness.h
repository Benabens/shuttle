/*
 * harness.h - a deliberately tiny unit-test harness.
 *
 * A test file defines TEST(name) functions and a main() that calls RUN(name)
 * for each of them and returns HARNESS_DONE(). Failed checks are reported with
 * file:line and the expression; the test keeps going so one run shows every
 * failure. REQUIRE() aborts the current test when continuing makes no sense.
 */
#ifndef SHUTTLE_HARNESS_H
#define SHUTTLE_HARNESS_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int h_checks;
static int h_failures;
static const char *h_current = "";

#define H_FAIL_(fmt_expr)                                                   \
    do {                                                                    \
        h_failures++;                                                       \
        fprintf(stderr, "%s:%d: [%s] ", __FILE__, __LINE__, h_current);     \
        fmt_expr;                                                           \
        fputc('\n', stderr);                                                \
    } while (0)

#define CHECK(cond)                                                         \
    do {                                                                    \
        h_checks++;                                                         \
        if (!(cond))                                                        \
            H_FAIL_(fprintf(stderr, "check failed: %s", #cond));            \
    } while (0)

#define CHECK_EQ(a, b)                                                      \
    do {                                                                    \
        long long h_a_ = (long long)(a), h_b_ = (long long)(b);             \
        h_checks++;                                                         \
        if (h_a_ != h_b_)                                                   \
            H_FAIL_(fprintf(stderr, "%s == %s failed (%lld vs %lld)",       \
                            #a, #b, h_a_, h_b_));                           \
    } while (0)

#define CHECK_EQ_U(a, b)                                                    \
    do {                                                                    \
        unsigned long long h_a_ = (unsigned long long)(a);                  \
        unsigned long long h_b_ = (unsigned long long)(b);                  \
        h_checks++;                                                         \
        if (h_a_ != h_b_)                                                   \
            H_FAIL_(fprintf(stderr, "%s == %s failed (0x%llx vs 0x%llx)",   \
                            #a, #b, h_a_, h_b_));                           \
    } while (0)

#define CHECK_STR(a, b)                                                     \
    do {                                                                    \
        const char *h_a_ = (a), *h_b_ = (b);                                \
        h_checks++;                                                         \
        if (strcmp(h_a_, h_b_) != 0)                                        \
            H_FAIL_(fprintf(stderr, "%s == %s failed (\"%s\" vs \"%s\")",   \
                            #a, #b, h_a_, h_b_));                           \
    } while (0)

#define CHECK_MEM(a, b, n)                                                  \
    do {                                                                    \
        h_checks++;                                                         \
        if (memcmp((a), (b), (n)) != 0)                                     \
            H_FAIL_(fprintf(stderr, "memory %s and %s differ", #a, #b));    \
    } while (0)

#define REQUIRE(cond)                                                       \
    do {                                                                    \
        h_checks++;                                                         \
        if (!(cond)) {                                                      \
            H_FAIL_(fprintf(stderr, "requirement failed: %s", #cond));      \
            return;                                                         \
        }                                                                   \
    } while (0)

#define TEST(name) static void name(void)

#define RUN(name)                                                           \
    do {                                                                    \
        int h_before_ = h_failures;                                         \
        h_current = #name;                                                  \
        name();                                                             \
        printf("  %s %s\n", h_failures == h_before_ ? "ok  " : "FAIL",      \
               #name);                                                      \
        fflush(stdout);                                                     \
    } while (0)

#define HARNESS_DONE()                                                      \
    (printf("%d checks, %d failed\n", h_checks, h_failures),                \
     h_failures == 0 ? 0 : 1)

#endif
