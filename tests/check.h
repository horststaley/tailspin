/* A minimal test harness: CHECK records a failure and carries on. */
#ifndef TAILSPIN_CHECK_H
#define TAILSPIN_CHECK_H

#include <stdio.h>
#include <string.h>

static int check_failures;
static int check_count;

#define CHECK(cond)                                                                            \
    do {                                                                                       \
        check_count++;                                                                         \
        if (!(cond)) {                                                                         \
            check_failures++;                                                                  \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond);           \
        }                                                                                      \
    } while (0)

#define CHECK_STR(actual, expected)                                                            \
    do {                                                                                       \
        const char *check_a_ = (actual), *check_e_ = (expected);                               \
        check_count++;                                                                         \
        if (check_a_ == NULL || check_e_ == NULL || strcmp(check_a_, check_e_) != 0) {         \
            check_failures++;                                                                  \
            fprintf(stderr, "%s:%d: %s is \"%s\", want \"%s\"\n", __FILE__, __LINE__, #actual, \
                    check_a_ != NULL ? check_a_ : "(null)",                                    \
                    check_e_ != NULL ? check_e_ : "(null)");                                   \
        }                                                                                      \
    } while (0)

/* Prints the result and gives main's exit status. */
static inline int check_report(const char *suite)
{
    if (check_failures > 0) {
        fprintf(stderr, "%s: %d of %d checks failed\n", suite, check_failures, check_count);
        return 1;
    }
    printf("%s: all %d checks passed\n", suite, check_count);
    return 0;
}

#endif
