INCLUDES=-I. -IMetaTrie -IMiniBench

LIB_SOURCES=main.c MetaTrie/util.c MiniBench/verify_trie.c MetaTrie/random.c MetaTrie/atomics.c MetaTrie/mt_debug.c
LIB_DEPS=${LIB_SOURCES} MetaTrie/atomics.h MetaTrie/config.h MetaTrie/cuckoo_trie.h MetaTrie/main.h MetaTrie/util.h \
					MetaTrie/key_object.h MetaTrie/cuckoo_trie_internal.h MetaTrie/random.h MetaTrie/mt_debug.h \
					leaf_bucket.h hint_cache.h qsbr_rcu.h simd_tag.h

TEST_SOURCES=MiniBench/test.c MetaTrie/random.c MiniBench/dataset.c MetaTrie/util.c
TEST_DEPS=${TEST_SOURCES} MetaTrie/cuckoo_trie.h MetaTrie/random.h MetaTrie/key_object.h MiniBench/dataset.h MetaTrie/util.h \
					leaf_bucket.h hint_cache.h qsbr_rcu.h simd_tag.h

BENCHMARK_SOURCES=MiniBench/benchmark.c MetaTrie/random.c MiniBench/dataset.c MetaTrie/util.c MiniBench/random_dist.c
BENCHMARK_DEPS=${BENCHMARK_SOURCES} MetaTrie/random.h MetaTrie/cuckoo_trie.h MiniBench/dataset.h MetaTrie/cuckoo_trie_internal.h MetaTrie/util.h \
					leaf_bucket.h hint_cache.h qsbr_rcu.h simd_tag.h
BINARIES=libcuckoo_trie.so libcuckoo_trie_debug.so test test_debug benchmark

# Without -fvisibility=hidden gcc assumes that all functions are exported and usually
# won't inline them
# OPTIMIZE_FLAGS=-O1 -fvisibility=hidden -flto -fno-strict-aliasing -fno-inline
OPTIMIZE_FLAGS=-O3 -fvisibility=hidden -flto -fno-strict-aliasing 

# Add -march=haswell to enable the bextr_u32 builtin
FLAGS=-march=haswell -Wreturn-type -Wuninitialized -Wunused-parameter ${INCLUDES}

CC ?= gcc

all: ${BINARIES}

clean:
	rm -f ${BINARIES}

libcuckoo_trie.so: Makefile ${LIB_DEPS}
	${CC} ${FLAGS} ${OPTIMIZE_FLAGS} -fPIC -shared -march=haswell -DNDEBUG -o $@ ${LIB_SOURCES} -lm 

libcuckoo_trie_debug.so: Makefile ${LIB_DEPS}
	${CC} ${FLAGS} -O1 -fPIC -shared -march=haswell -g -o $@ ${LIB_SOURCES} -lm 

test: Makefile ${TEST_DEPS}
	${CC} ${FLAGS} ${OPTIMIZE_FLAGS} -Wl,-rpath=. -o $@ ${TEST_SOURCES} libcuckoo_trie.so -lpthread 

test_debug: Makefile ${TEST_DEPS}
	${CC} ${FLAGS} -Wl,-rpath=. -g -DTEST_DEBUG -o $@ ${TEST_SOURCES} libcuckoo_trie_debug.so -lpthread 

benchmark: Makefile ${BENCHMARK_DEPS}
	${CC} ${FLAGS} ${OPTIMIZE_FLAGS} -Wl,-rpath=. -o $@ ${BENCHMARK_SOURCES} libcuckoo_trie.so -lpthread -lm 
