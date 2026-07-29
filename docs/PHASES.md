# Phase Roadmap and Guarantees

The repository implements the complete research roadmap as composable C++20
modules. “Implemented” means the behavior has a public API, deterministic tests,
and an executable local demonstration. It does not imply that networking,
durable storage, consensus, cloud control planes, or financial regulation have
been solved.

| Phase | Implementation | Primary API | Guarantee |
| --- | --- | --- | --- |
| 1 | Baseline matching engine | `MatchingEngine` | Atomic deterministic matching, cancellation, and expiry |
| 2 | Market-sharded concurrency | `ShardedMatchingEngine` | Independent market locks and striped job directories |
| 3 | Lock-free ingress primitive | `BoundedMpmcQueue<T>` | Bounded multi-producer/multi-consumer FIFO without mutexes |
| 4 | Constraint scheduling | `ConstraintScheduler`, `SchedulingPolicy` | Five replayable policies, priority queueing, fabric/fault constraints, comparable metrics |
| 5 | Auction pricing | `UniformPriceAuction` | Deterministic price/ID priority and one clearing price |
| 6 | Market maker | `ComputeMarketMaker` | Two-sided spread with bounded inventory skew |
| 7 | Distributed scheduling model | `SchedulerCluster` | Stable rendezvous assignment, replicas, heartbeat failover |
| 8 | Dynamic pricing | `DynamicPricingEngine` | Fixed-point utilization/demand adjustment with smoothing and bounds |
| 9 | Demand prediction market | `ComputePredictionMarket` | Fully collateralized binary order matching and deterministic settlement |

## Phase 2: sharded matching

Markets are assigned to a stable shard using `(GPU type, region)`. Provider
state remains within one shard. Job IDs and reservation locations use 64
independent stripes, avoiding a global directory lock on the submission path.

The design preserves global job-ID uniqueness while allowing unrelated markets
to match concurrently. Cross-market jobs are intentionally excluded; they would
require a transaction coordinator.

## Phase 3: lock-free ingress

`BoundedMpmcQueue<T>` implements a sequence-numbered ring buffer. Capacity is
rounded to a power of two at construction. `try_push` and `try_pop` are
nonblocking and make backpressure explicit instead of allocating when full.

The queue is an ingress primitive rather than a hidden background service.
Applications retain control of worker lifetime, retry policy, affinity, and
shutdown semantics.

## Phase 4: allocation and topology

Jobs may select:

- single-provider locality followed by cheapest splitting;
- cheapest-first allocation;
- fewest-provider allocation;
- a maximum provider count;
- required NVLink or InfiniBand;
- a maximum provider latency;
- a minimum number of explicit fault domains.

Provider inventory includes rack and fault-domain metadata. Fault-domain jobs
reserve at least one GPU in each required domain before filling remaining
capacity.

The scheduler experiment layer adds cheapest, latency, reliability, best-fit,
and balanced-utilization policies plus priority queueing, wait deadlines, region
fallback, and identical-workload comparisons. See
[SCHEDULER_RESEARCH.md](SCHEDULER_RESEARCH.md).

## Phase 4.5: authenticated live data boundary

Live capacity and public catalog pricing remain separate inputs:

- providers publish short-lived `CME-INVENTORY-V1` snapshots authenticated with
  HMAC-SHA256, issuer and key IDs, expiration, nonces, and replay rejection;
- AWS and Google collectors emit a shared timestamped price schema;
- exact GPU-type/region joins enrich only zero-priced provider inventory unless
  explicit overwrite is requested;
- normalized live job CSVs can replay the same authenticated inventory through
  all five scheduler policies.

Catalog listings are never interpreted as available capacity. See
[LIVE_DATA.md](LIVE_DATA.md) for the trust model and operations.

## Phases 5, 6, and 8: price formation

The batch auction sorts demand by descending limit price and supply by ascending
reserve price, with stable ID tie-breaking. Compatible orders trade at a uniform
marginal clearing price.

The dynamic pricer uses integer basis points and wide intermediate arithmetic.
It combines utilization deviation and queued demand, applies smoothing, and
clamps output to configured floors and ceilings.

The market maker centers a configured spread around the reference price. Long
inventory moves both quotes down; short inventory moves both up. Fill admission
enforces a hard inventory limit.

## Phase 7: distributed scheduler simulation

`SchedulerCluster` uses weighted rendezvous hashing to produce a stable primary
and ordered replicas for every market. Heartbeats restore health, timeouts mark
nodes unavailable, and assignment immediately fails over to the highest-ranked
healthy node.

This is the deterministic partitioning and failure model needed before adding a
transport. A production distributed scheduler would still need replicated
state, durable logs, leader fencing, idempotent RPCs, authentication, metrics,
and operator workflows.

## Phase 9: prediction market

Each market asks whether observed GPU demand reaches a threshold by a close
time. YES and NO limit orders cross when their maximum prices sum to the fixed
one-dollar payout. The midpoint of the mutually acceptable price interval is
used for deterministic fills.

Both sides escrow their maximum cost. Fills refund price improvement, and each
matched share deposits exactly one payout unit of collateral. Settlement refunds
unmatched orders and pays only winning shares, conserving account value.

## Integrated demonstration

```bash
./build/cme_sim
```

The simulation performs scheduler assignment, dynamic pricing, batch auction
clearing, sharded multi-provider allocation, and a prediction-market trade in
one deterministic run.
