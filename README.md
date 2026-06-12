# Scan Optimized Trie （SOT）

This repository contains the code used in our paper experiments. It is organized as:

- `MetaTrie/`: the Cuckoo Trie based index (as a library, `libcuckoo_trie`), adapted for our paper artifact.
- `MiniBench/`: benchmarking and testing tools (`benchmark`, `test`, `test_debug`) and dataset utilities.
- `other-benchmarked-indexes/`: third-party indexes used for comparison (ARTOLC, HOT, LITS, Wormhole, etc.).
- Root headers (`leaf_bucket.h`, `qsbr_rcu.h`, `hint_cache.h`, `simd_tag.h`): our custom components used by the library.

This artifact targets Linux on x86_64. It was built to reproduce experimental results and is not intended to be a production-ready index.

## Building

Run `make` in the repository root:

```sh
make
```

The build produces:
- `libcuckoo_trie.so`: shared library implementing the index API (see `API.md`).
- `benchmark`: benchmarking tool.
- `test` / `test_debug`: basic correctness tests.
- Debug variants (`*_debug`) are compiled with lower optimization and assertions enabled.

## Running

### Huge pages

The index uses 2MB huge pages for the underlying hash table.

On single-socket machines, allocate huge pages with:

```sh
sudo sh -c "echo 1000 > /sys/kernel/mm/hugepages/hugepages-2048kB/nr_hugepages"
```

### Benchmark example (jemalloc + THP)

For consistent performance, use an allocator that can back large allocations with huge pages (e.g., jemalloc + THP), and bind threads/NUMA as needed:

```sh
numactl --interleave=all env LD_PRELOAD=/usr/lib/x86_64-linux-gnu/libjemalloc.so MALLOC_CONF=thp:always ./benchmark mt-ycsb-d --threads 4 rand-16
```

## Benchmarking tool (`benchmark`)

```sh
./benchmark [flags] BENCHMARK DATASET
```

- `BENCHMARK`: `insert`, `mt-insert`, `pos-lookup`, `mt-pos-lookup`, `mem-usage`, `ycsb-a..f`, `mt-ycsb-a..f`, plus additional workloads used in our artifact.
- `DATASET`: path to a dataset file, or `rand-<k>` for a 10M random `k`-byte key dataset.

Common flags:
- `--threads <N>` (`mt-*` only)
- `--dataset-size <N>`
- `--trie-cells <N>`
- `--ycsb-uniform-dist`

## Test tool (`test`)

```sh
./test [flags] TEST
./test_debug [flags] TEST
```

Available tests include:
- `insert`
- `iter`
- `mt-insert-lookup`
- `mt-insert-scan`
- `mt-insert-succ`
- `mt-insert`

Flags:
- `-s <N>`: fixed RNG seed
- `-v`: verbose
- `-vv` (`test_debug` only): verbose + internal debug logs


## Acknowledgement

This artifact is built on top of the open-source Cuckoo Trie codebase and its benchmarking suite. We thank the original authors for releasing their implementation.

- Cuckoo Trie codebase: https://github.com/cuckoo-trie/cuckoo-trie-code
- Other benchmarked indexes: https://github.com/cuckoo-trie/other-benchmarked-indexes
