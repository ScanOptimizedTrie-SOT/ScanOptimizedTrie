#include "MetaTrie/cuckoo_trie.h"
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdatomic.h>


#define HINT_LOG2 21
#define HINT_SIZE (1u << HINT_LOG2)
#define HINT_MASK (HINT_SIZE - 1)

#define HINT_FAIL 4
#define HINT_TAG_BITS 6
#define HINT_INDEX_SHIFT 6

typedef struct {
    _Atomic uint8_t tag_and_flag;
} hint_entry;

static hint_entry g_hint[HINT_SIZE];
static int hint_kick_off_cnt = 0;
static int hint_insert_cnt = 0;

extern int hint_cnt;
extern int start_lookup;

EXPORT void debug_log(const char* format, ...);

// __attribute__((noinline))
static inline uint8_t hint_tag(uint64_t h, uint64_t depth) { //tag
    uint64_t x = h;
    x += depth;
    return (uint8_t)(x & ((1 << HINT_TAG_BITS) - 1));
}

static inline uint32_t hint_index(uint64_t h) {
    return (uint32_t)((h >> HINT_INDEX_SHIFT) & HINT_MASK);
}

// __attribute__((noinline))
static inline uint8_t hint_get(uint64_t hash){
    uint32_t idx = hint_index(hash);

    return atomic_load_explicit(&g_hint[idx].tag_and_flag, memory_order_relaxed);
}

// __attribute__((noinline))
static inline uint8_t hint_get_flag(uint64_t hash, uint64_t depth){
	uint8_t tag_and_flag = hint_get(hash);
	uint8_t store_tag = tag_and_flag >> 2;
    uint8_t is_secondary = tag_and_flag & 2;
	uint8_t qsbr_flag = tag_and_flag & 1;

	if(store_tag != hint_tag(hash, depth)){
		return HINT_FAIL;
	}

    debug_log("hint_get_flag: %lu, tag: %d, is_secondary: %d, qsbr_flag: %d\n", hash, store_tag, is_secondary, qsbr_flag);

	return (tag_and_flag & 0x3);
}

static inline void hint_put(uint64_t hash, uint64_t depth, uint8_t is_secondary, uint8_t qsbr_flag) {
    uint8_t tag = hint_tag(hash, depth);
    uint32_t idx = hint_index(hash);

    hint_insert_cnt++;

    uint8_t tag_and_flag = hint_get(hash);
    if(tag_and_flag != 0)
        hint_kick_off_cnt++;

    debug_log("hint_put: %lu\n", hash);

    uint8_t packed = (tag << 2) | (is_secondary << 1) | (qsbr_flag & 1);
    atomic_store_explicit(&g_hint[idx].tag_and_flag, packed, memory_order_relaxed);
}

static inline void hint_remove(uint64_t hash, uint64_t depth){
    uint32_t idx = hint_index(hash);

    (void) depth;

    debug_log("hint_remove: %lu\n", hash);

    atomic_store_explicit(&g_hint[idx].tag_and_flag, 0, memory_order_relaxed);
}

static inline void hint_update(uint64_t hash, uint64_t depth){
    uint8_t tag = hint_tag(hash, depth);
    uint32_t idx = hint_index(hash);

    uint8_t tag_and_flag = hint_get(hash);
	uint8_t store_tag = tag_and_flag >> 2;

    if(store_tag != hint_tag(hash, depth)){
        return;
    }

    debug_log("hint_update: %lu, flag: %d -> %d\n", hash, tag_and_flag & 1, (tag_and_flag & 1) ^ 1);

    tag_and_flag = tag_and_flag ^ 1;
    atomic_store_explicit(&g_hint[idx].tag_and_flag, tag_and_flag, memory_order_relaxed);
}
