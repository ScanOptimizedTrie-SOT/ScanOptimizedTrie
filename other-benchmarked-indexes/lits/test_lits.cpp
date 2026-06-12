#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

#include "../util.h"
#include "lits/lits.hpp"

static const uint64_t DEFAULT_VALUE = 0x12345678ULL;
static const uint64_t DEFAULT_YCSB_OPS = 20 * MILLION;

typedef struct {
    const char** keys;
    uint64_t num_keys;
    uint64_t key_bytes_total;
    char* owned_key_storage;
} lits_dataset_view;

static int cmp_lits_str_ptrs(const void* a, const void* b) {
    const char* const* pa = (const char* const*)a;
    const char* const* pb = (const char* const*)b;
    return lits::ustrcmp((lits::str)(*pa), (lits::str)(*pb));
}

static inline char hex_digit(uint8_t v) {
    static const char lut[] = "0123456789abcdef";
    return lut[v & 0xF];
}

static int build_lits_view(dataset_t* dataset, lits_dataset_view* out) {
    if (!dataset || !out) return 0;

    out->keys = NULL;
    out->num_keys = 0;
    out->key_bytes_total = 0;
    out->owned_key_storage = NULL;

    ct_key* keys = read_string_dataset(dataset);
    if (!keys) return 0;

    uint64_t n = dataset->num_keys;
    if (n == 0) return 0;

    int needs_hex_encode = 0;
    uint64_t key_bytes_total = 0;
    uint64_t total_encoded = 0;
    for (uint64_t i = 0; i < n; i++) {
        if (memchr(keys[i].bytes, 0, (size_t)keys[i].size) != NULL) needs_hex_encode = 1;
        key_bytes_total += (uint64_t)keys[i].size + 1;
        total_encoded += (uint64_t)keys[i].size * 2 + 1;
    }

    const char** keys_arr = (const char**)malloc(sizeof(const char*) * (size_t)n);
    if (!keys_arr) return 0;

    char* owned_key_storage = NULL;
    if (needs_hex_encode) {
        owned_key_storage = (char*)malloc((size_t)total_encoded);
        if (!owned_key_storage) {
            free((void*)keys_arr);
            return 0;
        }

        char* cur = owned_key_storage;
        for (uint64_t i = 0; i < n; i++) {
            const uint8_t* kb = keys[i].bytes;
            uint64_t ks = (uint64_t)keys[i].size;
            char* start = cur;
            for (uint64_t j = 0; j < ks; j++) {
                uint8_t b = kb[j];
                *cur++ = hex_digit((uint8_t)(b >> 4));
                *cur++ = hex_digit((uint8_t)(b & 0xF));
            }
            *cur++ = 0;
            keys_arr[i] = start;
        }

        key_bytes_total = total_encoded;
        printf("Info: dataset contains '\\0' bytes; using hex-encoded keys for LITS (%lu keys)\n", n);
    } else {
        for (uint64_t i = 0; i < n; i++) {
            keys_arr[i] = (const char*)keys[i].bytes;
        }
    }

    std::qsort(keys_arr, (size_t)n, sizeof(const char*), cmp_lits_str_ptrs);

    uint64_t w = 0;
    for (uint64_t i = 0; i < n; i++) {
        if (w == 0 || lits::ustrcmp((lits::str)keys_arr[i], (lits::str)keys_arr[w - 1]) != 0) {
            keys_arr[w++] = keys_arr[i];
        }
    }

    if (w < 1000) {
        printf("Error: not enough unique keys for LITS bulkload: %lu\n", w);
        free(owned_key_storage);
        free((void*)keys_arr);
        return 0;
    }

    if (w != n) {
        const char** shrunk = (const char**)realloc((void*)keys_arr, sizeof(const char*) * (size_t)w);
        if (shrunk) keys_arr = shrunk;
    }

    out->keys = keys_arr;
    out->num_keys = w;
    out->key_bytes_total = key_bytes_total;
    out->owned_key_storage = owned_key_storage;
    return 1;
}

static void free_lits_view(lits_dataset_view* view) {
    if (!view) return;
    free((void*)view->keys);
    free(view->owned_key_storage);
    view->keys = NULL;
    view->num_keys = 0;
    view->key_bytes_total = 0;
    view->owned_key_storage = NULL;
}

static void lits_bulkload_keys(lits::LITS* index, const char** keys, const uint64_t* vals, uint64_t nkeys) {
    if (!index || !keys || !vals) return;
    if (nkeys < 1000) nkeys = 1000;
    index->bulkload(keys, vals, (int)nkeys);
}

static void lits_bulkload(lits::LITS* index, const lits_dataset_view* view, uint64_t nkeys) {
    if (!index || !view) return;
    if (nkeys > view->num_keys) nkeys = view->num_keys;
    if (nkeys < 1000) nkeys = 1000;

    uint64_t* vals = (uint64_t*)malloc(sizeof(uint64_t) * (size_t)nkeys);
    if (!vals) return;
    for (uint64_t i = 0; i < nkeys; i++) vals[i] = i + 1;

    index->bulkload(view->keys, vals, (int)nkeys);
    free(vals);
}

static void fisher_yates_shuffle(std::vector<uint32_t>& idx) {
    for (uint32_t i = (uint32_t)idx.size(); i > 1; i--) {
        uint32_t j = (uint32_t)(rand_uint64() % i);
        uint32_t tmp = idx[i - 1];
        idx[i - 1] = idx[j];
        idx[j] = tmp;
    }
}

static void make_random_bulkload_split(const lits_dataset_view* view, uint64_t bulk_n,
                                       std::vector<const char*>& bulk_keys,
                                       std::vector<uint64_t>& bulk_vals,
                                       std::vector<const char*>& insert_keys) {
    bulk_keys.clear();
    bulk_vals.clear();
    insert_keys.clear();

    if (!view || view->num_keys == 0) return;
    if (bulk_n > view->num_keys) bulk_n = view->num_keys;
    if (bulk_n < 1000) bulk_n = 1000;

    std::vector<uint32_t> idx(view->num_keys);
    for (uint32_t i = 0; i < (uint32_t)view->num_keys; i++) idx[i] = i;
    fisher_yates_shuffle(idx);

    bulk_keys.reserve(bulk_n);
    insert_keys.reserve(view->num_keys - bulk_n);
    for (uint64_t i = 0; i < view->num_keys; i++) {
        uint32_t k = idx[(size_t)i];
        if (i < bulk_n) bulk_keys.push_back(view->keys[k]);
        else insert_keys.push_back(view->keys[k]);
    }

    std::sort(bulk_keys.begin(), bulk_keys.end(), [](const char* a, const char* b) {
        return lits::ustrcmp((lits::str)a, (lits::str)b) < 0;
    });

    bulk_vals.resize(bulk_keys.size());
    for (size_t i = 0; i < bulk_vals.size(); i++) bulk_vals[i] = (uint64_t)i + 1;
}

static void test_insert(dataset_t* dataset) {
    lits_dataset_view view;
    if (!build_lits_view(dataset, &view)) return;

    uint64_t bulk_n = (uint64_t)((double)view.num_keys * 0.8);
    if (bulk_n > view.num_keys) bulk_n = view.num_keys;

    lits::LITS index;
    stopwatch_t timer;

    std::vector<const char*> bulk_keys;
    std::vector<uint64_t> bulk_vals;
    std::vector<const char*> insert_keys;
    make_random_bulkload_split(&view, bulk_n, bulk_keys, bulk_vals, insert_keys);

    printf("Bulk loading...\n");
    lits_bulkload_keys(&index, bulk_keys.data(), bulk_vals.data(), bulk_keys.size());

    printf("Inserting...\n");
    uint64_t checksum = 0;
    stopwatch_start(&timer);
    for (size_t i = 0; i < insert_keys.size(); i++) {
        checksum += index.insert(insert_keys[i], DEFAULT_VALUE) ? 1 : 0;
        speculation_barrier();
    }
    float time_took = stopwatch_value(&timer);

    if (checksum == 0xFFFFFFFFFFFFULL) printf("Impossible!\n");
    report(time_took, insert_keys.size());

    index.destroy();
    free_lits_view(&view);
}

static void test_pos_lookup(dataset_t* dataset) {
    const uint64_t num_lookups = 10 * MILLION;

    lits_dataset_view view;
    if (!build_lits_view(dataset, &view)) return;

    lits::LITS index;
    stopwatch_t timer;

    printf("Bulk loading...\n");
    lits_bulkload(&index, &view, view.num_keys);

    printf("Creating workload...\n");
    std::vector<const char*> workload_keys;
    workload_keys.reserve(num_lookups);
    for (uint64_t i = 0; i < num_lookups; i++) {
        workload_keys.push_back(view.keys[rand_uint64() % view.num_keys]);
    }

    printf("Performing lookups...\n");
    uint64_t checksum = 0;
    stopwatch_start(&timer);
    for (uint64_t i = 0; i < num_lookups; i++) {
        lits::kv* kv = index.lookup(workload_keys[i]);
        if (!kv) {
            printf("Error: a key was not found!\n");
            return;
        }
        checksum += kv->v;
        speculation_barrier();
    }
    float time_took = stopwatch_value(&timer);

    if (checksum == 0xFFFFFFFFFFFFULL) printf("Impossible!\n");
    report(time_took, num_lookups);

    index.destroy();
    free_lits_view(&view);
}

static void test_mem_usage(dataset_t* dataset) {
    lits_dataset_view view;
    if (!build_lits_view(dataset, &view)) return;

    lits::LITS index;
    uint64_t start_mem = virt_mem_usage();
    lits_bulkload(&index, &view, view.num_keys);
    uint64_t end_mem = virt_mem_usage();

    uint64_t index_overhead = end_mem - start_mem;
    printf("Used %.1fMB (%.1fb/key)\n", index_overhead / 1.0e6, index_overhead / ((float)view.num_keys));
    printf("RESULT: keys=%lu bytes=%lu\n", view.num_keys, index_overhead);

    index.destroy();
    free_lits_view(&view);
}

static void generate_ycsb_workload(const char** bulk_keys, uint64_t bulk_n,
                                  const std::vector<const char*>& insert_keys,
                                  ycsb_workload* workload, const ycsb_workload_spec* base_spec) {
    ycsb_workload_spec spec = *base_spec;
    spec.num_ops = DEFAULT_YCSB_OPS;

    workload->ops = (ycsb_op*)malloc(sizeof(ycsb_op) * spec.num_ops);
    workload->num_ops = spec.num_ops;

    if (bulk_n < 1000) bulk_n = 1000;
    workload->initial_num_keys = bulk_n;

    rand_distribution dist;
    rand_distribution backward_dist;

    if (spec.distribution == DIST_UNIFORM) {
        rand_uniform_init(&dist, bulk_n);
    } else {
        rand_zipf_init(&dist, bulk_n, YCSB_SKEW);
    }

    rand_zipf_rank_init(&backward_dist, bulk_n, YCSB_SKEW);

    dynamic_buffer_t workload_buf;
    dynamic_buffer_init(&workload_buf);

    uint64_t inserts_so_far = 0;
    uint64_t total_inserts = (uint64_t)(spec.op_type_probs[YCSB_INSERT] * (double)spec.num_ops);
    if (total_inserts > insert_keys.size()) total_inserts = insert_keys.size();

    for (uint64_t i = 0; i < spec.num_ops; i++) {
        ycsb_op* op = &(workload->ops[i]);
        op->type = choose_ycsb_op_type(spec.op_type_probs);

        if (inserts_so_far == total_inserts && op->type == YCSB_INSERT) {
            i--;
            continue;
        }

        const char* key_ptr = NULL;
        uint64_t data_pos;
        uint64_t data_size;

        switch (op->type) {
            case YCSB_READ:
            case YCSB_SCAN: {
                key_ptr = bulk_keys[rand_dist(&dist)];
                data_size = sizeof(blob_t) + strlen(key_ptr) + 1;
                data_pos = dynamic_buffer_extend(&workload_buf, data_size);
                blob_t* b = (blob_t*)(workload_buf.ptr + data_pos);
                b->size = (uint32_t)(data_size - sizeof(blob_t));
                memcpy(b->bytes, key_ptr, b->size);
                op->data_pos = data_pos;
                break;
            }

            case YCSB_READ_LATEST: {
                uint64_t backwards = rand_dist(&backward_dist);
                if (backwards < inserts_so_far) {
                    key_ptr = insert_keys[(size_t)(inserts_so_far - 1 - backwards)];
                } else {
                    uint64_t back2 = backwards - inserts_so_far;
                    if (back2 >= bulk_n) back2 %= bulk_n;
                    key_ptr = bulk_keys[bulk_n - 1 - back2];
                }

                data_size = sizeof(blob_t) + strlen(key_ptr) + 1;
                data_pos = dynamic_buffer_extend(&workload_buf, data_size);
                blob_t* b = (blob_t*)(workload_buf.ptr + data_pos);
                b->size = (uint32_t)(data_size - sizeof(blob_t));
                memcpy(b->bytes, key_ptr, b->size);
                op->data_pos = data_pos;
                break;
            }

            case YCSB_UPDATE:
            case YCSB_RMW: {
                key_ptr = bulk_keys[rand_dist(&dist)];
                data_size = sizeof(blob_t) + strlen(key_ptr) + 1;
                data_pos = dynamic_buffer_extend(&workload_buf, data_size);
                blob_t* b = (blob_t*)(workload_buf.ptr + data_pos);
                b->size = (uint32_t)(data_size - sizeof(blob_t));
                memcpy(b->bytes, key_ptr, b->size);
                op->data_pos = data_pos;
                break;
            }

            case YCSB_INSERT: {
                if (inserts_so_far >= total_inserts) {
                    i--;
                    continue;
                }
                key_ptr = insert_keys[(size_t)inserts_so_far];
                inserts_so_far++;

                data_size = sizeof(blob_t) + strlen(key_ptr) + 1;
                data_pos = dynamic_buffer_extend(&workload_buf, data_size);
                blob_t* b = (blob_t*)(workload_buf.ptr + data_pos);
                b->size = (uint32_t)(data_size - sizeof(blob_t));
                memcpy(b->bytes, key_ptr, b->size);
                op->data_pos = data_pos;
                break;
            }

            default:
                printf("Error: unknown YCSB op type\n");
                exit(1);
        }
    }

    workload->data_buf = workload_buf.ptr;
}

static void execute_ycsb_workload(lits::LITS* index, ycsb_workload* workload) {
    uint64_t checksum = 0;
    for (uint64_t i = 0; i < workload->num_ops; i++) {
        ycsb_op* op = &(workload->ops[i]);
        blob_t* b = (blob_t*)(workload->data_buf + op->data_pos);
        const char* key = (const char*)b->bytes;

        switch (op->type) {
            case YCSB_READ:
            case YCSB_READ_LATEST: {
                lits::kv* kv = index->lookup(key);
                if (!kv) {
                    printf("Error: a key was not found!\n");
                    exit(1);
                }
                checksum += kv->v;
                speculation_barrier();
                break;
            }

            case YCSB_INSERT: {
                checksum += index->insert(key, DEFAULT_VALUE) ? 1 : 0;
                speculation_barrier();
                break;
            }

            case YCSB_UPDATE: {
                (void)index->upsert(key, DEFAULT_VALUE);
                speculation_barrier();
                break;
            }

            case YCSB_RMW: {
                lits::kv* kv = index->lookup(key);
                if (!kv) {
                    printf("Error: a key was not found!\n");
                    exit(1);
                }
                checksum += kv->v;
                (void)index->upsert(key, DEFAULT_VALUE);
                speculation_barrier();
                break;
            }

            case YCSB_SCAN: {
                uint64_t range_size = (rand_dword() % 100) + 1;
                auto it = index->find(key);
                for (uint64_t j = 0; j < range_size && it.not_finish(); j++) {
                    lits::kv* kv = it.getKV();
                    if (!kv) break;
                    checksum += kv->v;
                    it.next();
                }
                speculation_barrier();
                break;
            }

            default:
                printf("Error: unknown YCSB op\n");
                exit(1);
        }
    }

    if (checksum == 0xFFFFFFFFFFFFULL) printf("Impossible!\n");
}

typedef struct {
    lits::LITS* index;
    ycsb_workload workload;
    std::mutex* mu;
    int use_lock;
    uint64_t checksum;
    uint64_t rand_state;
} mt_ycsb_thread_ctx;

static void* mt_ycsb_thread(void* arg) {
    mt_ycsb_thread_ctx* ctx = (mt_ycsb_thread_ctx*)arg;
    uint64_t checksum = 0;

    for (uint64_t i = 0; i < ctx->workload.num_ops; i++) {
        ycsb_op* op = &(ctx->workload.ops[i]);
        blob_t* b = (blob_t*)(ctx->workload.data_buf + op->data_pos);
        const char* key = (const char*)b->bytes;

        if (ctx->use_lock) ctx->mu->lock();
        switch (op->type) {
            case YCSB_READ:
            case YCSB_READ_LATEST: {
                lits::kv* kv = ctx->index->lookup(key);
                if (!kv) {
                    printf("Error: a key was not found!\n");
                    exit(1);
                }
                checksum += kv->v;
                break;
            }

            case YCSB_INSERT: {
                checksum += ctx->index->insert(key, DEFAULT_VALUE) ? 1 : 0;
                break;
            }

            case YCSB_UPDATE: {
                (void)ctx->index->upsert(key, DEFAULT_VALUE);
                break;
            }

            case YCSB_RMW: {
                lits::kv* kv = ctx->index->lookup(key);
                if (!kv) {
                    printf("Error: a key was not found!\n");
                    exit(1);
                }
                checksum += kv->v;
                (void)ctx->index->upsert(key, DEFAULT_VALUE);
                break;
            }

            case YCSB_SCAN: {
                uint64_t range_size = (rand_dword_r(&ctx->rand_state) % 100) + 1;
                auto it = ctx->index->find(key);
                for (uint64_t j = 0; j < range_size && it.not_finish(); j++) {
                    lits::kv* kv = it.getKV();
                    if (!kv) break;
                    checksum += kv->v;
                    it.next();
                }
                break;
            }

            default:
                printf("Error: unknown YCSB op\n");
                exit(1);
        }
        if (ctx->use_lock) ctx->mu->unlock();

        speculation_barrier();
    }

    ctx->checksum = checksum;
    if (checksum == 0xFFFFFFFFFFFFULL) printf("Impossible!\n");
    return NULL;
}

static void test_ycsb(dataset_t* dataset, ycsb_workload_spec* spec, int is_workload_c) {
    lits_dataset_view view;
    if (!build_lits_view(dataset, &view)) return;

    uint64_t bulk_n;
    if (is_workload_c) {
        bulk_n = view.num_keys;
    } else {
        bulk_n = (uint64_t)((double)view.num_keys * 0.8);
        if (bulk_n < 1000) bulk_n = 1000;
    }

    std::vector<const char*> bulk_keys;
    std::vector<uint64_t> bulk_vals;
    std::vector<const char*> insert_keys;
    make_random_bulkload_split(&view, bulk_n, bulk_keys, bulk_vals, insert_keys);

    ycsb_workload workload;
    generate_ycsb_workload(bulk_keys.data(), bulk_keys.size(), insert_keys, &workload, spec);

    lits::LITS index;
    printf("Bulk loading...\n");
    lits_bulkload_keys(&index, bulk_keys.data(), bulk_vals.data(), bulk_keys.size());

    printf("Running...\n");
    stopwatch_t timer;
    stopwatch_start(&timer);
    execute_ycsb_workload(&index, &workload);
    float time_took = stopwatch_value(&timer);

    report(time_took, workload.num_ops);

    index.destroy();
    free(workload.ops);
    free(workload.data_buf);
    free_lits_view(&view);
}

static void test_mt_ycsb(dataset_t* dataset, ycsb_workload_spec* spec, int is_workload_c, unsigned int num_threads) {
    lits_dataset_view view;
    if (!build_lits_view(dataset, &view)) return;

    uint64_t bulk_n;
    if (is_workload_c) {
        bulk_n = view.num_keys;
    } else {
        bulk_n = (uint64_t)((double)view.num_keys * 0.8);
        if (bulk_n < 1000) bulk_n = 1000;
    }

    std::vector<const char*> bulk_keys;
    std::vector<uint64_t> bulk_vals;
    std::vector<const char*> insert_keys;
    make_random_bulkload_split(&view, bulk_n, bulk_keys, bulk_vals, insert_keys);

    lits::LITS index;
    printf("Bulk loading...\n");
    lits_bulkload_keys(&index, bulk_keys.data(), bulk_vals.data(), bulk_keys.size());

    int use_lock = 0;
    if (spec->op_type_probs[YCSB_INSERT] > 0 || spec->op_type_probs[YCSB_UPDATE] > 0 || spec->op_type_probs[YCSB_RMW] > 0) {
        use_lock = 1;
    }

    std::mutex mu;

    std::vector<mt_ycsb_thread_ctx> thread_contexts(num_threads);
    printf("Generating workloads...\n");
    for (unsigned int i = 0; i < num_threads; i++) {
        uint64_t first = (uint64_t)insert_keys.size() * i / num_threads;
        uint64_t last = (uint64_t)insert_keys.size() * (i + 1) / num_threads;
        std::vector<const char*> insert_slice;
        insert_slice.reserve((size_t)(last - first));
        for (uint64_t j = first; j < last; j++) insert_slice.push_back(insert_keys[(size_t)j]);

        ycsb_workload workload;
        generate_ycsb_workload(bulk_keys.data(), bulk_keys.size(), insert_slice, &workload, spec);

        thread_contexts[i].index = &index;
        thread_contexts[i].workload = workload;
        thread_contexts[i].mu = &mu;
        thread_contexts[i].use_lock = use_lock;
        thread_contexts[i].checksum = 0;
        thread_contexts[i].rand_state = rand_uint64() ^ (((uint64_t)i + 1) * 0x9e3779b97f4a7c15ULL);
    }

    printf("Running...\n");
    stopwatch_t timer;
    stopwatch_start(&timer);
    run_multiple_threads(mt_ycsb_thread, (int)num_threads, thread_contexts.data(), (int)sizeof(mt_ycsb_thread_ctx));
    float time_took = stopwatch_value(&timer);

    report_mt(time_took, spec->num_ops * num_threads, (int)num_threads);

    for (unsigned int i = 0; i < num_threads; i++) {
        free(thread_contexts[i].workload.ops);
        free(thread_contexts[i].workload.data_buf);
    }
    index.destroy();
    free_lits_view(&view);
}

static const flag_spec_t FLAGS[] = {
    { "--threads", 1 },
    { "--dataset-size", 1 },
    { "--profiler-pid", 1 },
    { "--ycsb-uniform-dist", 0 },
    { NULL, 0 }
};

int main(int argc, char** argv) {
    args_t* args = parse_args(FLAGS, argc, argv);
    if (args == NULL || args->num_args != 2) {
        printf("Usage: %s [options] test-name dataset\n", argv[0]);
        return 1;
    }

    (void)get_int_flag(args, "--profiler-pid", 0);
    uint64_t dataset_size = get_uint64_flag(args, "--dataset-size", DATASET_ALL_KEYS);
    int num_threads = get_int_flag(args, "--threads", 4);

    dataset_t dataset;
    seed_and_print();
    int ok = init_dataset(&dataset, args->args[1], dataset_size);
    if (!ok) {
        printf("Error creating dataset.\n");
        return 1;
    }

    const char* test_name = args->args[0];

    if (!strcmp(test_name, "insert")) {
        test_insert(&dataset);
        return 0;
    }

    if (!strcmp(test_name, "pos-lookup")) {
        test_pos_lookup(&dataset);
        return 0;
    }

    if (!strcmp(test_name, "mem-usage")) {
        test_mem_usage(&dataset);
        return 0;
    }

    ycsb_workload_spec ycsb_spec;
    int is_ycsb = 0;
    int is_workload_c = 0;

    if (!strcmp(test_name, "ycsb-a") || !strcmp(test_name, "mt-ycsb-a")) {
        static const ycsb_workload_spec spec = { {0.5, 0, 0.5, 0, 0, 0}, DEFAULT_YCSB_OPS, DIST_ZIPF };
        ycsb_spec = spec;
        is_ycsb = 1;
    } else if (!strcmp(test_name, "ycsb-b") || !strcmp(test_name, "mt-ycsb-b")) {
        static const ycsb_workload_spec spec = { {0.95, 0, 0.05, 0, 0, 0}, DEFAULT_YCSB_OPS, DIST_ZIPF };
        ycsb_spec = spec;
        is_ycsb = 1;
    } else if (!strcmp(test_name, "ycsb-c") || !strcmp(test_name, "mt-ycsb-c")) {
        static const ycsb_workload_spec spec = { {1.0, 0, 0, 0, 0, 0}, DEFAULT_YCSB_OPS, DIST_ZIPF };
        ycsb_spec = spec;
        is_ycsb = 1;
        is_workload_c = 1;
    } else if (!strcmp(test_name, "ycsb-d") || !strcmp(test_name, "mt-ycsb-d")) {
        static const ycsb_workload_spec spec = { {0, 0.95, 0, 0.05, 0, 0}, DEFAULT_YCSB_OPS, DIST_ZIPF };
        ycsb_spec = spec;
        is_ycsb = 1;
    } else if (!strcmp(test_name, "ycsb-e") || !strcmp(test_name, "mt-ycsb-e")) {
        static const ycsb_workload_spec spec = { {0, 0, 0, 0.05, 0.95, 0}, DEFAULT_YCSB_OPS, DIST_ZIPF };
        ycsb_spec = spec;
        is_ycsb = 1;
    } else if (!strcmp(test_name, "ycsb-f") || !strcmp(test_name, "mt-ycsb-f")) {
        static const ycsb_workload_spec spec = { {0.5, 0, 0, 0, 0, 0.5}, DEFAULT_YCSB_OPS, DIST_ZIPF };
        ycsb_spec = spec;
        is_ycsb = 1;
    }

    if (is_ycsb) {
        if (has_flag(args, "--ycsb-uniform-dist")) {
            ycsb_spec.distribution = DIST_UNIFORM;
        }
        if (!strncmp(test_name, "mt-", 3)) {
            test_mt_ycsb(&dataset, &ycsb_spec, is_workload_c, (unsigned int)num_threads);
        } else {
            test_ycsb(&dataset, &ycsb_spec, is_workload_c);
        }
        return 0;
    }

    printf("Unknown test name '%s'\n", test_name);
    return 1;
}
