// test/test_util.h — the tiny host-test harness (matrix2's pattern:
// each test file carries its own main behind TEST_MAIN; here each
// file IS its own program compiled directly with g++).
#pragma once
#include <cstdio>
#include <cstring>

static int g_failures = 0;

#define CHECK(e)                                                        \
    do {                                                                \
        if (!(e)) {                                                     \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #e);         \
            ++g_failures;                                               \
        }                                                               \
    } while (0)

#define CHECK_STR(a, b)                                                 \
    do {                                                                \
        if (strcmp((a), (b)) != 0) {                                    \
            printf("FAIL %s:%d: [%s] != [%s]\n", __FILE__, __LINE__,    \
                   (a), (b));                                           \
            ++g_failures;                                               \
        }                                                               \
    } while (0)

static int report(const char* name) {
    if (g_failures) {
        printf("%s: %d FAILURE(S)\n", name, g_failures);
        return 1;
    }
    printf("%s: all green\n", name);
    return 0;
}
