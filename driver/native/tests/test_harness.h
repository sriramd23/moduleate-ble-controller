/*
 * test_harness.h - minimal self-contained native test harness.
 *
 * Deliberately dependency-free: no external unit-test framework is installed
 * for this project, and the same harness must remain compilable by an
 * embedded cross-compiler later.  It reports counts and exits non-zero on any
 * failure so CTest and CI can gate on it.
 *
 * These are SOFTWARE tests.  Passing them establishes nothing about real
 * ADS1115 silicon (evidence origin: native_test, never hardware).
 */

#ifndef TEST_HARNESS_H
#define TEST_HARNESS_H

#include <stdint.h>

typedef void (*test_fn_t)(void);

/* Registers one test.  Aborts the process if the fixed registry is full,
 * rather than silently dropping a test and reporting a smaller suite. */
void test_register(const char *name, test_fn_t fn);

/* Runs every registered test.  Returns 0 only if all checks passed. */
int test_run_all(void);

/* Check primitives.  Each records a failure and continues, so one run
 * reports every broken expectation rather than only the first. */
void test_check_bool(int ok, const char *file, int line, const char *expr);
void test_check_i64(long long got, long long want, const char *file, int line,
                    const char *expr);
void test_check_u64(unsigned long long got, unsigned long long want,
                    const char *file, int line, const char *expr);
void test_check_status(int got, int want, const char *file, int line,
                       const char *expr);
void test_check_bytes(const uint8_t *got, const uint8_t *want, size_t len,
                      const char *file, int line, const char *expr);

#define CHECK(expr) test_check_bool((expr) ? 1 : 0, __FILE__, __LINE__, #expr)

#define CHECK_EQ(got, want) \
    test_check_i64((long long)(got), (long long)(want), __FILE__, __LINE__, \
                   #got " == " #want)

#define CHECK_EQ_U(got, want)                                       \
    test_check_u64((unsigned long long)(got),                       \
                   (unsigned long long)(want), __FILE__, __LINE__,  \
                   #got " == " #want)

/* Separate from CHECK_EQ so failures print the status names. */
#define CHECK_STATUS(got, want) \
    test_check_status((int)(got), (int)(want), __FILE__, __LINE__, #got)

#define CHECK_BYTES(got, want, len) \
    test_check_bytes((got), (want), (len), __FILE__, __LINE__, #got)

/* Each test source file exposes one registration entry point. */
void register_encoding_tests(void);
void register_wire_tests(void);
void register_bounded_tests(void);
void register_argument_tests(void);

#endif /* TEST_HARNESS_H */
