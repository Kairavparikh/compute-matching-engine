# Compute Matching Engine and Exchange Research Platform

[![CI](https://github.com/Kairavparikh/compute-matching-engine/actions/workflows/ci.yml/badge.svg)](https://github.com/Kairavparikh/compute-matching-engine/actions/workflows/ci.yml)

A deterministic, thread-safe C++20 engine that allocates heterogeneous GPU
inventory under capacity, price, GPU-type, region, and duration constraints.
The repository begins with a low-latency matching core and builds through
concurrent allocation, auctions, dynamic pricing, distributed-scheduler
simulation, and a collateralized compute-demand prediction market.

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
- Market-sharded concurrent matching with striped job directories
- Bounded lock-free multi-producer/multi-consumer ingress queue
- NVLink, InfiniBand, latency, provider-count, rack, and fault-domain constraints
- Uniform-price auctions, dynamic pricing, and inventory-aware market making
- Rendezvous-hashed scheduler assignment with heartbeat failover
- Fully collateralized binary compute-demand prediction markets
- Five constraint-scheduling policies with identical-workload research replay
- Authenticated, expiring provider snapshots with HMAC, key rotation, and replay
  protection
- Timestamped AWS and Google public GPU price-catalog collectors
- Responsive compute-market terminal with live simulation, deterministic replay,
  verified-data import, market-maker controls, and Playwright coverage

## Build and test

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Install the library and consume it through CMake:

```bash
cmake --install build --prefix ./install
```

```cmake
find_package(cme CONFIG REQUIRED)
target_link_libraries(your_target PRIVATE cme::cme)
```

CI installs the package into an isolated prefix, configures a separate consumer
project, links it through `find_package`, and runs the resulting executable.

Run the included replay:

```bash
./build/cme_cli examples/workload.csv
```

Run the end-to-end exchange simulation:

```bash
./build/cme_sim
```

Compare all scheduler policies on the same 10,000-job workload:

```bash
./build/cme_scheduler_experiment 10000 42
```

See [docs/SCHEDULER_RESEARCH.md](docs/SCHEDULER_RESEARCH.md) for policy
semantics, metric definitions, methodology, and recorded results.

Replay a public historical production GPU trace:

```bash
./scripts/fetch_alibaba_gpu_v2023.sh
./build/cme_scheduler_experiment --alibaba-v2023 \
  data/alibaba-gpu-v2023/openb_node_list_gpu_node.csv \
  data/alibaba-gpu-v2023/openb_pod_list_gpuspec33.csv
```

The trace contains observed production inventory and workload data, not live
capacity or prices. See [docs/REAL_DATA.md](docs/REAL_DATA.md) for provenance,
field mappings, limitations, and the distinction between synthetic, historical,
and live inputs.

Verify an authenticated provider snapshot and run it through every scheduler:

```bash
export CME_PROVIDER_HMAC_KEY='development-only-secret'
./scripts/sign_inventory.py \
  examples/provider_inventory.csv /tmp/provider.snapshot \
  --issuer provider-a --key-id development-2026
./build/cme_live_data verify /tmp/provider.snapshot
./build/cme_scheduler_experiment \
  --live /tmp/provider.snapshot examples/scheduler_jobs.csv
```

Provider signing happens at the provider boundary; production secrets should
come from a secret manager rather than shell history. Cloud catalog collection,
HTTPS streaming, key rotation, freshness, replay protection, and operational
limitations are covered in [docs/LIVE_DATA.md](docs/LIVE_DATA.md).

Run a benchmark with 1,000 providers and 100,000 jobs:

```bash
./build/cme_benchmark 1000 100000
./build/cme_benchmark --providers 1000 --jobs 100000 --threads 8
./build/cme_sharded_benchmark 100000 8 16
```

Generate the complete PRD benchmark matrix and a concurrent scaling sweep:

```bash
./scripts/run_benchmark_matrix.sh build benchmark-results.csv
```

See [docs/BENCHMARKS.md](docs/BENCHMARKS.md) for methodology and a recorded
baseline. Results depend on hardware, compiler, build type, and workload; no
performance claim is hard-coded into the engine.

## Market terminal

The `web/` application is a real-time visualization and experimentation layer.
It includes the GPU order book, provider inventory, demand queue, executed
matches, reservation timeline, market-maker strategies, utilization, latency,
throughput, price history, and the market event stream.

Run it with Node 22.13 or newer:

```bash
cd web
npm ci
npm run dev
```

The terminal keeps data provenance visible:

- **Simulation** uses a deterministic browser-side workload model.
- **Replay** replays the same seeded workload for scheduler comparisons.
- **Live data** starts with no provider capacity. It accepts normalized output
  from the authenticated C++ snapshot verifier and can augment exact
  `(GPU type, region)` matches with timestamped public cloud catalog prices.

Public price catalogs are reference prices, not evidence of immediately
available capacity. No comprehensive public real-time GPU exchange feed exists,
so the application never relabels simulated data as external live market data.
See [docs/LIVE_DATA.md](docs/LIVE_DATA.md) for collection and verification.

Run the frontend quality gates:

```bash
npm run lint
npm test
npx playwright install chromium
npm run test:e2e
```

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
baseline. The v0.2 `ShardedMatchingEngine` and `BoundedMpmcQueue` provide the
parallel-market and lock-free comparison points while preserving this reference
implementation.

The full design, invariants, failure behavior, and Phase 2 boundaries are in
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

The implementation status and honest boundary of every roadmap phase are in
[docs/PHASES.md](docs/PHASES.md).

## Repository layout

```text
include/cme/       Public library API
src/               Engine and replay implementation
apps/              Workload replay and integrated simulation CLIs
benchmarks/        Baseline and sharded synthetic benchmarks
tests/             Baseline, concurrency, queue, market, and failover tests
examples/          Sample workload
scripts/           Benchmark matrix and macOS profiling helpers
docs/              Architecture and benchmark methodology
web/               Live market terminal and browser test suite
```

## Current status

The complete V1–V9 research roadmap is implemented. The suite covers
deterministic matching, capacity conservation, topology constraints,
transactional rejection, expiry, striped concurrency, MPMC transfer integrity,
auction clearing, dynamic price bounds, market-maker inventory, scheduler
failover, prediction collateral, overflow boundaries, and replay equivalence.

The distributed phase is deliberately a scheduler and failure simulation. This
repository does not claim to include a production network transport, consensus
protocol, durable replicated log, Kubernetes integration, payments, or cloud
deployment.
