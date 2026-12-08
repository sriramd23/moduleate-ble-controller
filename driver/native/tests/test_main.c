/*
 * test_main.c - harness implementation and suite entry point.
 *
 * Evidence origin: native_test.  A pass here is a software result only.
 */

#include "test_harness.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ads1115.h"

#define MAX_TESTS 128

typedef struct {
    const char *name;
    test_fn_t fn;
} entry_t;

static entry_t g_tests[MAX_TESTS];
static size_t g_test_count;
static const char *g_current;
static unsigned long g_checks;
static unsigned long g_failures;
static unsigned long g_current_failures;

void test_register(const char *name, test_fn_t fn)
{
    if (g_test_count >= MAX_TESTS) {
        /* Refuse to silently run a smaller suite than the source declares. */
        fprintf(stderr, "FATAL: test registry full, cannot register '%s'\n",
                name);
        exit(3);
    }
    g_tests[g_test_count].name = name;
    g_tests[g_test_count].fn = fn;
    g_test_count++;
}

static void record_failure(const char *file, int line, const char *expr,
                           const char *detail)
{
    g_failures++;
    g_current_failures++;
    fprintf(stderr, "  FAIL %s:%d  [%s]  %s\n    %s\n", file, line,
            g_current == NULL ? "?" : g_current, expr, detail);
}

void test_check_bool(int ok, const char *file, int line, const char *expr)
{
    g_checks++;
    if (!ok) {
        record_failure(file, line, expr, "expected true");
    }
}

void test_check_i64(long long got, long long want, const char *file, int line,
                    const char *expr)
{
    char detail[128];
    g_checks++;
    if (got != want) {
        snprintf(detail, sizeof(detail), "got %lld (0x%llX), want %lld (0x%llX)",
                 got, (unsigned long long)got, want, (unsigned long long)want);
        record_failure(file, line, expr, detail);
    }
}

void test_check_u64(unsigned long long got, unsigned long long want,
                    const char *file, int line, const char *expr)
{
    char detail[128];
    g_checks++;
    if (got != want) {
        snprintf(detail, sizeof(detail), "got %llu (0x%llX), want %llu (0x%llX)",
                 got, got, want, want);
        record_failure(file, line, expr, detail);
    }
}

void test_check_status(int got, int want, const char *file, int line,
                       const char *expr)
{
    char detail[160];
    g_checks++;
    if (got != want) {
        snprintf(detail, sizeof(detail), "got %s (%d), want %s (%d)",
                 ads1115_status_name((ads1115_status_t)got), got,
                 ads1115_status_name((ads1115_status_t)want), want);
        record_failure(file, line, expr, detail);
    }
}

void test_check_bytes(const uint8_t *got, const uint8_t *want, size_t len,
                      const char *file, int line, const char *expr)
{
    char detail[256];
    size_t i;
    size_t off;

    g_checks++;
    if (got != NULL && want != NULL && memcmp(got, want, len) == 0) {
        return;
    }
    off = 0;
    off += (size_t)snprintf(detail + off, sizeof(detail) - off, "got");
    for (i = 0; i < len && off < sizeof(detail) - 8u; i++) {
        off += (size_t)snprintf(detail + off, sizeof(detail) - off, " %02X",
                                got == NULL ? 0u : got[i]);
    }
    off += (size_t)snprintf(detail + off, sizeof(detail) - off, " | want");
    for (i = 0; i < len && off < sizeof(detail) - 8u; i++) {
        off += (size_t)snprintf(detail + off, sizeof(detail) - off, " %02X",
                                want == NULL ? 0u : want[i]);
    }
    record_failure(file, line, expr, detail);
}

int test_run_all(void)
{
    size_t i;
    unsigned long failed_tests = 0;

    printf("ModuleATE ADS1115 core - native software tests\n");
    printf("Evidence origin: native_test. Not a hardware result.\n\n");

    for (i = 0; i < g_test_count; i++) {
        g_current = g_tests[i].name;
        g_current_failures = 0;
        g_tests[i].fn();
        if (g_current_failures == 0u) {
            printf("ok   %s\n", g_tests[i].name);
        } else {
            printf("FAIL %s (%lu failed checks)\n", g_tests[i].name,
                   g_current_failures);
            failed_tests++;
        }
    }
    g_current = NULL;

    printf("\n%zu tests, %lu checks, %lu failed checks in %lu tests\n",
           g_test_count, g_checks, g_failures, failed_tests);
    if (g_test_count == 0u) {
        fprintf(stderr, "FATAL: no tests registered\n");
        return 3;
    }
    return (g_failures == 0u) ? 0 : 1;
}

int main(void)
{
    register_encoding_tests();
    register_wire_tests();
    register_bounded_tests();
    register_argument_tests();
    return test_run_all();
}
