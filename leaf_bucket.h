#ifndef _INCLUDE_LEAF_BUCKET_H_
#define _INCLUDE_LEAF_BUCKET_H_

#include "MetaTrie/cuckoo_trie.h"
#include "MetaTrie/key_object.h"
#include "MetaTrie/config.h"
#include "qsbr_rcu.h"
#include "MetaTrie/status.h"
#include "simd_tag.h"
#include "MetaTrie/small_pointer.h"

#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef __SSE4_2__
#include <nmmintrin.h>
#endif


#define LEAF_BUCKET_STATE_EMPTY 0
#define LEAF_BUCKET_STATE_IN_USE 1

#define LEAF_BUCKET_SYNC_CLEAN 0
#define LEAF_BUCKET_SYNC_DIRTY 1

#define LEAF_BUCKET_FLAG_HAS_MIRROR 0x1

typedef struct  __attribute__((aligned(64))) ct_leaf_bucket {
    uint8_t size;
    uint8_t state;
    uint8_t sync_state;
    uint8_t flags;

#ifdef LEAF_BUCKET_TAG_BITS_16
    uint16_t tags[LEAF_BUCKET_SIZE];
#endif
#ifdef LEAF_BUCKET_TAG_BITS_8
    uint8_t tags[LEAF_BUCKET_SIZE];
#endif

    ct_kv* kvs[LEAF_BUCKET_SIZE];

    struct ct_leaf_bucket* next;
} ct_leaf_bucket;

static inline int leaf_bucket_has_mirror(const ct_leaf_bucket* b) {
    return b && ((b->flags & LEAF_BUCKET_FLAG_HAS_MIRROR) != 0);
}

static inline ct_kv* kv_at(const ct_leaf_bucket* b, int i) {
    return b->kvs[i];
}

static inline void set_kv_at(ct_leaf_bucket* b, int i, ct_kv* kv) {
    b->kvs[i] = kv;
}

#ifdef LEAF_BUCKET_CNT
extern ct_leaf_bucket* cnt_leaf_buckets[LEAF_BUCKET_CNT];
extern int leaf_bucket_idx;
#endif

// hash tag
#ifdef OPTIMIZE_TAG
static inline uint32_t ct_crc32c_sw(uint32_t crc, const uint8_t* p, size_t n) {
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        for (int k = 0; k < 8; ++k) {
            uint32_t mask = (uint32_t)-(int)(crc & 1);
            crc = (crc >> 1) ^ (0x82F63B78u & mask); // reflected CRC32C poly
        }
    }
    return ~crc;
}

static inline uint32_t ct_crc32c(uint32_t seed, const void* data, size_t n) {
#ifdef __SSE4_2__
    const uint8_t* p = (const uint8_t*)data;
    uint32_t crc = ~seed;
#if defined(__x86_64__)
    while (n >= 8) {
        crc = (uint32_t)_mm_crc32_u64((uint64_t)crc, *(const uint64_t*)p);
        p += 8; n -= 8;
    }
#endif
    while (n--) crc = _mm_crc32_u8(crc, *p++);
    return ~crc;
#else
    return ct_crc32c_sw(seed, (const uint8_t*)data, n);
#endif
}

#ifdef MULTITHREADING
static inline uint16_t leaf_bucket_load_tag(const ct_leaf_bucket* b, int i) {
    return __atomic_load_n(&b->tags[i], __ATOMIC_ACQUIRE);
}
static inline void leaf_bucket_store_tag(ct_leaf_bucket* b, int i, uint16_t v) {
    __atomic_store_n(&b->tags[i], v, __ATOMIC_RELEASE);
}
#else
static inline uint16_t leaf_bucket_load_tag(const ct_leaf_bucket* b, int i) { return b->tags[i]; }
static inline void leaf_bucket_store_tag(ct_leaf_bucket* b, int i, uint16_t v) { b->tags[i] = v; }
#endif

#ifdef LEAF_BUCKET_TAG_BITS_16
static inline uint16_t tag_for_key(uint64_t key_size, const uint8_t* key_bytes) {
    uint32_t crc = ct_crc32c(0x9e3779b9u, key_bytes, (size_t)key_size);
    crc ^= (uint32_t)key_size * 0x85ebca6bu;       // mix length (helps some patterns)
    crc ^= (crc >> 16);
    return (uint16_t)crc;
}
static inline uint16_t tag_for_kv(const ct_kv* kv) {
    return tag_for_key(kv_key_size((ct_kv*)kv), kv_key_bytes((ct_kv*)kv));
}
#endif
#ifdef LEAF_BUCKET_TAG_BITS_8
static inline uint8_t tag_for_key(uint64_t key_size, const uint8_t* key_bytes) {
    uint32_t crc = ct_crc32c(0x9e3779b9u, key_bytes, (size_t)key_size);
    crc ^= (uint32_t)key_size * 0x85ebca6bu;       // mix length (helps some patterns)
    crc ^= (crc >> 16);
    return (uint8_t)crc;
}
static inline uint8_t tag_for_kv(const ct_kv* kv) {
    return tag_for_key(kv_key_size((ct_kv*)kv), kv_key_bytes((ct_kv*)kv));
}
#endif

#endif

// qsbr-rcu

#ifndef LEAF_BUCKET_RCU_RETIRE
static inline void leaf_bucket_rcu_retire(ct_leaf_bucket* old_b) {
    (void)old_b;
}
#else
void leaf_bucket_rcu_retire(ct_leaf_bucket* old_b);
#endif

/* ------------------------ Read-only helpers ------------------------ */

static inline uint8_t qsbr_leaf_bucket_size(const ct_leaf_bucket* b) {
    return b ? b->size : 0;
}

static inline ct_kv* qsbr_leaf_bucket_kv_at(const ct_leaf_bucket* b, int i) {
    if (!b) return NULL;
    int n = (int)b->size;
    if (i < 0 || i >= n) return NULL;
    return kv_at(b, i);
}

static inline ct_kv* qsbr_leaf_bucket_min(const ct_leaf_bucket* b) {
    ct_kv* ret = qsbr_leaf_bucket_kv_at(b, 0);
    return ret;
}

static inline ct_kv* qsbr_leaf_bucket_max(const ct_leaf_bucket* b) {
    // rcu_update();
    if (!b || b->size == 0) {
        // rcu_quiescent();
        return NULL;
    }
    ct_kv* ret = kv_at(b, (int)b->size - 1);
    // rcu_quiescent();
    return ret;
}

static inline int qsbr_leaf_bucket_lower_bound(const ct_leaf_bucket* b, uint64_t key_size, uint8_t* key_bytes) {
    if (!b) {
        return 0;
    }
    int n = (int)b->size;

    int lo = 0;
    int hi = n;
    while (lo < hi) {
        int mid = lo + ((hi - lo) >> 1);
        int cmp = kv_key_compare_to(kv_at(b, mid), key_size, key_bytes);
        if (cmp < 0) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

// __attribute__((noinline))
static inline ct_kv* qsbr_leaf_bucket_lookup(const ct_leaf_bucket* b, uint64_t key_size, uint8_t* key_bytes) {
    if (!b) return NULL;
    rcu_update();

#ifdef OPTIMIZE_TAG
#ifdef LEAF_BUCKET_TAG_BITS_8
    uint8_t target_tag = tag_for_key(key_size, key_bytes);
#endif
#ifdef OPTIMIZE_SIMD
    int i = 0;
    for (; i + 8 <= LEAF_BUCKET_SIZE; i += 8) {
        uint64_t x;
        uint64_t m;

        x = ((uint64_t)b->tags[i + 0] <<  0) |
            ((uint64_t)b->tags[i + 1] <<  8) |
            ((uint64_t)b->tags[i + 2] << 16) |
            ((uint64_t)b->tags[i + 3] << 24) |
            ((uint64_t)b->tags[i + 4] << 32) |
            ((uint64_t)b->tags[i + 5] << 40) |
            ((uint64_t)b->tags[i + 6] << 48) |
            ((uint64_t)b->tags[i + 7] << 56);

        m = hasvalue8(x, target_tag);
        while (m) {
            int bit = __builtin_ctzll(m);
            int slot = bit >> 3;
            int idx = i + slot;

            if (idx < b->size) {
                ct_kv* cur = kv_at(b, idx);
                if (kv_key_compare_to(cur, key_size, key_bytes) == 0) {
                    rcu_quiescent();
                    return cur;
                }
            }

            m &= m - 1;
        }
    }

    for (; i < b->size; ++i) {
        ct_kv* cur = kv_at(b, i);
        if (b->tags[i] == target_tag && kv_key_compare_to(cur, key_size, key_bytes) == 0) {
            rcu_quiescent();
            return cur;
        }
    }
#else
    for (int i = 0; i < b->size; ++i) {
        ct_kv* cur = kv_at(b, i);
        if (b->tags[i] == target_tag && kv_key_compare_to(cur, key_size, key_bytes) == 0) {
            rcu_quiescent();
            return cur;
        }
    }
#endif
#else
    for (int i = 0; i < b->size; ++i) {
        ct_kv* cur = kv_at(b, i);
        int cmp = kv_key_compare_to(cur, key_size, key_bytes);
        if (cmp == 0) {
            rcu_quiescent();
            return cur;
        }
        if (cmp > 0) break;
    }
#endif
    rcu_quiescent();
    return NULL;
}

static inline ct_kv* qsbr_leaf_bucket_lookup_unsafe(const ct_leaf_bucket* b, uint64_t key_size, uint8_t* key_bytes) {
    if (!b) return NULL;

#ifdef OPTIMIZE_TAG
#ifdef LEAF_BUCKET_TAG_BITS_16
    uint16_t target_tag = tag_for_key(key_size, key_bytes);
#endif
#ifdef LEAF_BUCKET_TAG_BITS_8
    uint8_t target_tag = tag_for_key(key_size, key_bytes);
#endif
    for (int i = 0; i < b->size; ++i) {
        ct_kv* cur = kv_at(b, i);
        if (b->tags[i] == target_tag && kv_key_compare_to(cur, key_size, key_bytes) == 0) {
            return cur;
        }
    }
#else

    for (int i = 0; i < b->size; ++i) {
        ct_kv* cur = kv_at(b, i);
        int cmp = kv_key_compare_to(cur, key_size, key_bytes);
        if (cmp == 0) {
            return cur;
        }
        if (cmp > 0) break;
    }
#endif
    return NULL;
}

static inline int leaf_bucket_insert_sorted_unsafe(ct_leaf_bucket* bucket, ct_kv* kv) {
    int n = (int)bucket->size;
    assert(n < LEAF_BUCKET_SIZE);
    int pos = 0;
    for (; pos < n; ++pos) {
        ct_kv* cur = kv_at(bucket, pos);
        int cmp = kv_key_compare(cur, kv);
        if (cmp >= 0) break;
    }

    for (int i = n; i > pos; --i) {
        bucket->kvs[i] = bucket->kvs[i - 1];
#ifdef OPTIMIZE_TAG
        bucket->tags[i] = bucket->tags[i - 1];
#endif
    }
    set_kv_at(bucket, pos, kv);
#ifdef OPTIMIZE_TAG
    bucket->tags[pos] = tag_for_kv(kv);
#endif
    bucket->size = (uint8_t)(n + 1);
    return SI_OK;
}

static inline int qsbr_leaf_bucket_insert_sorted(ct_leaf_bucket* old_b, ct_kv* kv, ct_leaf_bucket** out_new) {
    assert(out_new);
    if (!old_b) return SI_FAIL;

    int old_n = (int)old_b->size;
    if (old_n >= LEAF_BUCKET_SIZE) return SI_FAIL;

    if (leaf_bucket_has_mirror(old_b)) {
        ct_leaf_bucket* nb = old_b->next;
        if (!nb) return SI_FAIL;
        while (__atomic_load_n(&nb->sync_state, __ATOMIC_ACQUIRE) != LEAF_BUCKET_SYNC_CLEAN) {
            rcu_poll();
            sched_yield();
        }

        if (__builtin_expect((int)nb->size != old_n, 0)) {
            return SI_RETRY;
        }

        int ret = leaf_bucket_insert_sorted_unsafe(nb, kv);
        if (ret != SI_OK) return ret;

        __atomic_store_n(&old_b->sync_state, LEAF_BUCKET_SYNC_DIRTY, __ATOMIC_RELEASE);

        *out_new = nb;
        return SI_OK;
    }

    ct_leaf_bucket* nb = NULL;
    void* mem = NULL;
    if (posix_memalign(&mem, 64, sizeof(ct_leaf_bucket)) != 0) {
        return SI_FAIL;
    }
    nb = (ct_leaf_bucket*)mem;

    memcpy(nb, old_b, sizeof(*nb));
    nb->state = LEAF_BUCKET_STATE_IN_USE;
    nb->sync_state = LEAF_BUCKET_SYNC_CLEAN;
    nb->flags = 0;
    nb->next = NULL;

    int ret = leaf_bucket_insert_sorted_unsafe(nb, kv);
    if (ret != SI_OK) {
        free(nb);
        return ret;
    }

    *out_new = nb;
    return SI_OK;
}

static inline int qsbr_leaf_bucket_replace_by_key(ct_leaf_bucket* old_b,
                                                  uint64_t key_size, uint8_t* key_bytes,
                                                  ct_kv* new_kv,
                                                  ct_leaf_bucket** out_new) {
    assert(out_new);
    if (!old_b) return SI_RETRY;

    int n = (int)old_b->size;

    int idx = -1;

#ifdef OPTIMIZE_TAG
#ifdef LEAF_BUCKET_TAG_BITS_16
    uint16_t target_tag = tag_for_key(key_size, key_bytes);
#endif
#ifdef LEAF_BUCKET_TAG_BITS_8
    uint8_t target_tag = tag_for_key(key_size, key_bytes);
#endif
    for (int i = 0; i < n; ++i) {
        if (old_b->tags[i] == target_tag && kv_key_compare_to(kv_at(old_b, i), key_size, key_bytes) == 0) {
            idx = i;
            break;
        }
    }
#else
    for (int i = 0; i < n; ++i) {
        ct_kv* cur = kv_at(old_b, i);
        int cmp = kv_key_compare_to(cur, key_size, key_bytes);
        if (cmp == 0) { idx = i; break; }
        if (cmp > 0) break;
    }
#endif

    if (idx < 0) {
        return SI_RETRY;
    }

    set_kv_at(old_b, idx, new_kv);
    ct_leaf_bucket* m = old_b->next;
    if (m)
        set_kv_at(m, idx, new_kv);

    *out_new = old_b;
    return SI_OK;
}

static inline void qsbr_leaf_bucket_sync(void* p) {
    ct_leaf_bucket* b = (ct_leaf_bucket*)p;
    if (!b) return;

    if (__atomic_load_n(&b->sync_state, __ATOMIC_ACQUIRE) != LEAF_BUCKET_SYNC_DIRTY) {
        return;
    }

    ct_leaf_bucket* src = b->next;
    if (!src) return;

    uint8_t sz = __atomic_load_n(&src->size, __ATOMIC_ACQUIRE);
    b->size = sz;

#ifdef OPTIMIZE_TAG
    memcpy(b->tags, src->tags, sizeof(b->tags));
#endif
    memcpy(b->kvs, src->kvs, sizeof(b->kvs));

    __atomic_store_n(&b->sync_state, LEAF_BUCKET_SYNC_CLEAN, __ATOMIC_RELEASE);
}

static inline void qsbr_leaf_bucket_retire(void* p) {
    ct_leaf_bucket* b = (ct_leaf_bucket*)p;
    if (!b) return;
    if (leaf_bucket_has_mirror(b)) {
        qsbr_leaf_bucket_sync(p);
        return;
    }
    free(b);
}


static inline int leaf_bucket_snapshot(const ct_leaf_bucket* b, ct_kv** out_kvs, void* out_tags) {

    assert(out_kvs);

    int n = (int)__atomic_load_n(&b->size, __ATOMIC_ACQUIRE);
    if (n < 0) n = 0;
    if (n > LEAF_BUCKET_SIZE) n = LEAF_BUCKET_SIZE;

    for (int i = 0; i < n; ++i) {
        out_kvs[i] = kv_at(b, i);
    }

#ifdef OPTIMIZE_TAG
    if (out_tags) {
#ifdef LEAF_BUCKET_TAG_BITS_16
        uint16_t* tags = (uint16_t*)out_tags;
        for (int i = 0; i < n; ++i) {
            tags[i] = (uint16_t)__atomic_load_n(&b->tags[i], __ATOMIC_ACQUIRE);
        }
#endif
#ifdef LEAF_BUCKET_TAG_BITS_8
        uint8_t* tags = (uint8_t*)out_tags;
        for (int i = 0; i < n; ++i) {
            tags[i] = (uint8_t)__atomic_load_n(&b->tags[i], __ATOMIC_ACQUIRE);
        }
#endif
    }
#else
    (void)out_tags;
#endif

    return n;
}

static inline int leaf_bucket_lower_bound_in_snapshot(ct_kv* const* snap_kvs, int n, uint64_t key_size, uint8_t* key_bytes) {
    if (!snap_kvs || n <= 0) return 0;

    for (int i = 0; i < n; ++i) {
        ct_kv* cur = snap_kvs[i];
        if (!cur) 
            continue;

        if (kv_key_compare_to(cur, key_size, key_bytes) >= 0) 
            return i;
    }
    return n;
}

#endif
