/* FAKE <stdatomic.h> for the single-thread native BLE test only (shadows the
 * toolchain header via include order). Plain loads/stores: no atomicity or
 * memory-ordering property is modelled or claimed. */
#ifndef FAKE_STDATOMIC_H
#define FAKE_STDATOMIC_H
#include <stdbool.h>

typedef unsigned atomic_uint;
typedef bool atomic_bool;
typedef int atomic_int;

bool fake_atomic_exchange_bool(bool *p, bool v);
bool fake_atomic_cas_int(int *p, int *expected, int desired);
bool fake_atomic_cas_uint(unsigned *p, unsigned *expected, unsigned desired);

#define atomic_load(p) (*(p))
#define atomic_store(p, v) ((void)(*(p) = (v)))
#define atomic_exchange(p, v) fake_atomic_exchange_bool((p), (v))
#define atomic_compare_exchange_strong(p, e, d) \
    _Generic((p), int *: fake_atomic_cas_int, unsigned *: fake_atomic_cas_uint)((p), (e), (d))

#endif
