# Benchmarks

## Methodology

The synthetic benchmark builds all providers and jobs before timing begins.
Each submitter records end-to-end `submit_job` latency using
`std::chrono::steady_clock`. The workload seed defaults to 42, provider ordering
is deterministic, and all jobs are accepted. Reported percentiles are calculated
from individual job samples.

The benchmark includes reservation creation and capacity mutation. It excludes
provider generation, job generation, file I/O, and reservation cleanup.

Run the complete matrix:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./scripts/run_benchmark_matrix.sh build benchmark-results.csv
```

## Recorded baseline

Recorded July 28, 2026 on an ARM64 Apple Silicon MacBook Air, Apple Clang 21,
CMake 3.30.4, Release configuration. Each row is one run, so these values are
evidence for this environment rather than universal guarantees.

### Single submitter

| Providers | Jobs | Throughput (jobs/s) | p50 (µs) | p95 (µs) | p99 (µs) |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 10 | 1,000,000 | 7,294,423 | 0.08 | 0.12 | 0.25 |
| 100 | 1,000,000 | 6,596,549 | 0.12 | 0.12 | 0.25 |
| 1,000 | 1,000,000 | 3,412,740 | 0.25 | 0.46 | 0.67 |
| 10,000 | 1,000,000 | 249,592 | 3.58 | 9.08 | 10.54 |

The Phase 1 target of 100,000 requests/second and sub-100 µs request latency was
met for every recorded provider scale.

### Concurrent submitters

1,000 providers and 100,000 jobs:

| Threads | Throughput (jobs/s) | p50 (µs) | p95 (µs) | p99 (µs) |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 3,239,658 | 0.25 | 0.50 | 0.62 |
| 2 | 1,778,245 | 0.29 | 2.75 | 19.92 |
| 4 | 929,596 | 1.04 | 22.04 | 50.38 |
| 8 | 495,122 | 1.04 | 88.75 | 171.38 |

The concurrent sweep exposes the expected contention from the Phase 1 global
write lock. That is an intentional, measured baseline for market sharding or a
partitioned command-queue design in Phase 2.

### Sharded engine scaling

The v0.2 sharded benchmark distributes jobs across 16 independent markets and
uses 16 market shards plus 64 job-directory stripes:

| Threads | Throughput (jobs/s) |
| ---: | ---: |
| 1 | 2,403,396 |
| 2 | 4,458,439 |
| 4 | 4,518,693 |
| 8 | 4,083,522 |

These single-run figures were recorded on the same machine as the baseline.
They demonstrate parallel market progress rather than guaranteeing linear
scaling; allocator behavior, CPU frequency, market distribution, and shard
contention all affect the result.

Run this sweep directly:

```bash
./build/cme_sharded_benchmark 100000 1 16
./build/cme_sharded_benchmark 100000 2 16
./build/cme_sharded_benchmark 100000 4 16
./build/cme_sharded_benchmark 100000 8 16
```

## Profiling

On macOS, record a Time Profiler trace with:

```bash
./scripts/profile_macos.sh build cme-profile.trace
```

For reliable comparisons:

- use the same machine, compiler, build type, arguments, and seed;
- close unrelated CPU-intensive applications;
- run multiple trials and report distributions rather than only the best run;
- keep raw CSV results outside source control unless they document a release.
