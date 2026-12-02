/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Small header-only atomics.
 *
 * Uses the GCC/Clang __atomic builtins (C11 memory model) when the compiler
 * advertises them and falls back to the older __sync builtins that psp-gcc
 * provides.  No libatomic is required on the PSP: the int/uint32_t operations
 * map to inline instructions there.
 *
 * These operate on ordinary volatile storage, not on C11 _Atomic objects.  All
 * accesses to the same word must go through one of these helpers. */
#ifndef PF_ATOMIC_H
#define PF_ATOMIC_H

#include <stdint.h>

#if defined(__ATOMIC_SEQ_CST)
#define PF_ATOMIC_HAS_BUILTINS 1
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L && \
    !defined(__STDC_NO_ATOMICS__)
#define PF_ATOMIC_HAS_BUILTINS 1
#else
#define PF_ATOMIC_HAS_BUILTINS 0
#endif

#if PF_ATOMIC_HAS_BUILTINS

static inline int pf_atomic_load(volatile int *p)
{
    return __atomic_load_n((int *)p, __ATOMIC_SEQ_CST);
}

static inline void pf_atomic_store(volatile int *p, int v)
{
    __atomic_store_n((int *)p, v, __ATOMIC_SEQ_CST);
}

static inline int pf_atomic_xchg(volatile int *p, int v)
{
    return __atomic_exchange_n((int *)p, v, __ATOMIC_SEQ_CST);
}

/* Adds v and returns the new value. */
static inline int pf_atomic_add(volatile int *p, int v)
{
    return __atomic_add_fetch((int *)p, v, __ATOMIC_SEQ_CST);
}

static inline uint32_t pf_atomic_load_u32(volatile uint32_t *p)
{
    return __atomic_load_n((uint32_t *)p, __ATOMIC_SEQ_CST);
}

static inline void pf_atomic_store_u32(volatile uint32_t *p, uint32_t v)
{
    __atomic_store_n((uint32_t *)p, v, __ATOMIC_SEQ_CST);
}

static inline uint32_t pf_atomic_xchg_u32(volatile uint32_t *p, uint32_t v)
{
    return __atomic_exchange_n((uint32_t *)p, v, __ATOMIC_SEQ_CST);
}

static inline uint32_t pf_atomic_add_u32(volatile uint32_t *p, uint32_t v)
{
    return __atomic_add_fetch((uint32_t *)p, v, __ATOMIC_SEQ_CST);
}

#else

static inline int pf_atomic_load(volatile int *p)
{
    return __sync_val_compare_and_swap((int *)p, 0, 0);
}

static inline void pf_atomic_store(volatile int *p, int v)
{
    (void)__sync_lock_test_and_set((int *)p, v);
}

static inline int pf_atomic_xchg(volatile int *p, int v)
{
    return __sync_lock_test_and_set((int *)p, v);
}

static inline int pf_atomic_add(volatile int *p, int v)
{
    return __sync_add_and_fetch((int *)p, v);
}

static inline uint32_t pf_atomic_load_u32(volatile uint32_t *p)
{
    return __sync_val_compare_and_swap((uint32_t *)p, 0u, 0u);
}

static inline void pf_atomic_store_u32(volatile uint32_t *p, uint32_t v)
{
    (void)__sync_lock_test_and_set((uint32_t *)p, v);
}

static inline uint32_t pf_atomic_xchg_u32(volatile uint32_t *p, uint32_t v)
{
    return __sync_lock_test_and_set((uint32_t *)p, v);
}

static inline uint32_t pf_atomic_add_u32(volatile uint32_t *p, uint32_t v)
{
    return __sync_add_and_fetch((uint32_t *)p, v);
}

#endif

#endif
