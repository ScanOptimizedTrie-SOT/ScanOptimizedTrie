#include <pthread.h>
#include <stdatomic.h>
#include <sched.h>
#include <stdint.h>
#include <stdlib.h>

#ifndef MAX_RCU_THREADS
#define MAX_RCU_THREADS 32
#endif

typedef void (*rcu_free_fn)(void*);

typedef struct rcu_retired_node {
    void* ptr;
    rcu_free_fn free_fn;
    uint64_t retire_epoch;
    struct rcu_retired_node* next;
} rcu_retired_node;

typedef struct {
    _Atomic uint64_t epoch; 
} rcu_thread_state;

static _Atomic uint64_t g_rcu_epoch = 1;
static rcu_thread_state g_rcu_threads[MAX_RCU_THREADS];
static _Atomic uint32_t g_rcu_thread_alloc = 0;

static pthread_key_t g_rcu_tid_key;
static pthread_once_t g_rcu_once = PTHREAD_ONCE_INIT;

static void rcu_make_key(void) {
    (void)pthread_key_create(&g_rcu_tid_key, NULL);
}

static __thread int tls_rcu_id = -1;
static __thread uint32_t tls_rcu_batch = 0;

// read/create a thread id for the current thread
static inline uint32_t rcu_thread_id(void) {
    if (__builtin_expect(tls_rcu_id >= 0, 1))
        return (uint32_t)tls_rcu_id;

    uint32_t id = atomic_fetch_add_explicit(&g_rcu_thread_alloc, 1, memory_order_relaxed);
    if (id >= MAX_RCU_THREADS) abort();
    tls_rcu_id = (int)id;

    return id;
}

static inline void rcu_update(void) {
    if (1) { 
        uint32_t id = rcu_thread_id();
        uint64_t e = atomic_load_explicit(&g_rcu_epoch, memory_order_relaxed);
        atomic_store_explicit(&g_rcu_threads[id].epoch, e, memory_order_release);
    }
}

static inline void rcu_quiescent(void) {
    uint32_t id = rcu_thread_id();
    atomic_store_explicit(&g_rcu_threads[id].epoch, 0, memory_order_release);
}

static inline void rcu_synchronize(void) {
    uint64_t target = atomic_fetch_add_explicit(&g_rcu_epoch, 1, memory_order_acq_rel) + 1;
    uint32_t spins = 0;
    for (;;) {
        int all_passed = 1;
        uint32_t n = atomic_load_explicit(&g_rcu_thread_alloc, memory_order_acquire);
        for (uint32_t i = 0; i < n; ++i) {
            uint64_t seen =
                atomic_load_explicit(&g_rcu_threads[i].epoch, memory_order_acquire);
            if (seen == 0) continue;       // quiescent
            if (seen < target) { all_passed = 0; break; }
        }
        if (all_passed) return;

#if defined(__x86_64__) || defined(__i386__)
        __builtin_ia32_pause();
#else
        __asm__ __volatile__("" ::: "memory");
#endif
        if ((++spins & 0x3FFu) == 0)
            sched_yield();
    }
}

static __thread rcu_retired_node* tls_retire_list = NULL;

static inline void rcu_retire(void* ptr, rcu_free_fn fn) {
    if (!ptr) return;
    rcu_retired_node* n = (rcu_retired_node*)malloc(sizeof(*n));
    if (!n) abort();
    n->ptr = ptr;
    n->free_fn = fn;
    n->retire_epoch = atomic_load_explicit(&g_rcu_epoch, memory_order_acquire);
    n->next = tls_retire_list;
    tls_retire_list = n;
}

static inline void rcu_poll(void) {
    if (!tls_retire_list) return;

    rcu_synchronize();

    uint64_t now = atomic_load_explicit(&g_rcu_epoch, memory_order_acquire);

    rcu_retired_node** pp = &tls_retire_list;
    while (*pp) {
        rcu_retired_node* cur = *pp;
        if (cur->retire_epoch < now) {
            *pp = cur->next;
            cur->free_fn(cur->ptr);
            free(cur);
        } else {
            pp = &cur->next;
        }
    }
}