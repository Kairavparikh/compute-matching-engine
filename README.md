# Compute Matching Engine

A deterministic, thread-safe C++20 engine that allocates heterogeneous GPU
inventory under capacity, price, GPU-type, region, and duration constraints.
It is deliberately an engine—not a cloud marketplace.

## Highlights

- Price-time-style order book keyed by `(GPU type, region)`, then price and
  provider ID
- Single-provider preference followed by deterministic cheapest-first splitting
- Atomic capacity reservation under concurrent submissions
- Cancellation and min-heap-driven reservation expiry
- Integer micro-dollar pricing to avoid floating-point nondeterminism
- CSV workload replay, synthetic latency benchmark, and dependency-free tests
- Reproducible benchmark matrix with concurrent-submitter scaling
- GCC/Clang CI plus AddressSanitizer and UndefinedBehaviorSanitizer coverage

## Build and test

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Run the included replay:

```bash
./build/cme_cli examples/workload.csv
```

Run a benchmark with 1,000 providers and 100,000 jobs:

```bash
./build/cme_benchmark 1000 100000
./build/cme_benchmark --providers 1000 --jobs 100000 --threads 8
```

Generate the complete PRD benchmark matrix and a concurrent scaling sweep:

```bash
./scripts/run_benchmark_matrix.sh build benchmark-results.csv
```

See [docs/BENCHMARKS.md](docs/BENCHMARKS.md) for methodology and a recorded
baseline. Results depend on hardware, compiler, build type, and workload; no
performance claim is hard-coded into the engine.

## Public API

```cpp
cme::MatchingEngine engine;

engine.add_provider({
    .id = 1,
    .gpu_type = "H100",
    .region = "us-east",
    .quantity = 64,
    .price_per_gpu_hour = 2'750'000, // $2.75 in micro-dollars
});

auto result = engine.submit_job({
    .id = 42,
    .gpu_type = "H100",
    .region = "us-east",
    .quantity = 24,
    .max_price_per_gpu_hour = 3'000'000,
    .duration = std::chrono::hours(6),
    .allow_split = true,
});
```

Provider `quantity` means currently available GPUs. `ProviderState::reserved`
tracks allocated GPUs, and `total_quantity()` is their sum. Updating a provider
sets its new available quantity. GPU type or region cannot change while that
provider has active reservations. A provider with reservations cannot be
removed.

## Matching semantics

1. Reject invalid or previously seen job IDs.
2. Select the exact `(GPU type, region)` market.
3. Search providers in ascending `(price, provider ID)` order.
4. Prefer the cheapest provider able to satisfy the entire job.
5. If none can and splitting is enabled, allocate cheapest-first across providers.
6. Commit all capacity atomically or reject without changing inventory.

Rejected job IDs remain consumed. This makes retries explicit and ensures an
identical workload has identical outcomes.

## Replay format

The parser intentionally accepts a small, allocation-light command format:

```text
ADD,id,gpu,region,quantity,price_micros
UPDATE,id,gpu,region,available_quantity,price_micros
REMOVE,id
SUBMIT,id,gpu,region,quantity,max_price_micros,duration_ms,allow_split,label
CANCEL,id
ADVANCE,milliseconds
```

`ADVANCE` moves the replay's deterministic simulated clock and expires due
reservations. Lines beginning with `#` are comments.

## Architecture

```text
submit_job
    |
    +-- exclusive state lock (linearization point)
    +-- expire due reservations
    +-- indexed market lookup
    +-- deterministic allocation plan
    +-- atomic inventory commit
    +-- reservation map + expiry min-heap

queries
    +-- shared state lock
```

The market index is a `std::map<MarketKey, std::set<Quote>>`. Provider and
reservation lookups are hash maps. Expiration is `O(log R)` per reservation.
Matching is `O(P)` in eligible providers in the worst case, without allocating
until an allocation plan is built.

The engine uses a shared mutex: queries can run concurrently, while mutations
are serialized for simple, auditable correctness. This is a sound Phase 1
baseline. Sharded market locks, command queues, arenas, and lock-free ingress
belong in later phases and can be measured against this implementation.

The full design, invariants, failure behavior, and Phase 2 boundaries are in
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Repository layout

```text
include/cme/       Public library API
src/               Engine and replay implementation
apps/              Workload replay CLI
benchmarks/        Deterministic synthetic benchmark
tests/             Unit, concurrency, expiry, and replay tests
examples/          Sample workload
scripts/           Benchmark matrix and macOS profiling helpers
docs/              Architecture and benchmark methodology
```

## Current status

Phase 1 is complete: all required provider, job, reservation, replay, query, and
benchmark operations are implemented. The test suite covers deterministic
matching, capacity conservation, transactional rejection, cancellation,
expiration, duplicate IDs, overflow boundaries, concurrent contention, and
replay equivalence.
