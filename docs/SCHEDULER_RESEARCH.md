# Constraint Scheduler Research

## Research question

How do scheduling objectives change acceptance, utilization, fragmentation,
cost, latency, reliability, and queueing when every policy receives the exact
same constrained workload?

`ConstraintScheduler` is a deterministic discrete-event simulator. It is
separate from the live matching engine so an experiment can replay identical
arrivals without wall-clock timing, thread interleaving, or previous policy
decisions contaminating the next run.

## Policies

| Policy | Primary ordering |
| --- | --- |
| `greedy_cheapest` | Lowest hourly price |
| `lowest_latency` | Lowest advertised provider latency |
| `highest_reliability` | Highest provider reliability |
| `best_fit` | Smallest provider that fits; largest partial provider otherwise |
| `balanced_utilization` | Lowest current reserved/total capacity ratio |

Preferred-region inventory is ordered before fallback inventory for every
policy. Price limits and hard constraints are filters, not scoring hints.
Stable provider IDs break final ties.

## Workload semantics

Each `ScheduledJob` contains:

- arrival time and duration;
- maximum queue wait;
- priority;
- preferred region and optional region fallback;
- GPU type, quantity, and maximum price;
- split and maximum-provider controls;
- NVLink, InfiniBand, latency, and fault-domain constraints.

At each simulated timestamp, the scheduler:

1. releases completed allocations;
2. admits new arrivals;
3. orders pending jobs by priority, arrival time, and job ID;
4. attempts scheduling under the selected policy;
5. rejects jobs whose wait deadline has expired.

This ordering allows a job to consume capacity released exactly at its deadline.

## Metric definitions

| Metric | Definition |
| --- | --- |
| Acceptance | Scheduled jobs / submitted jobs |
| Utilization | Time integral of used GPUs / total GPU capacity |
| External fragmentation | Time-weighted unavailable contiguity: `(available - largest provider block) / available`, calculated per GPU/region market |
| Reliability | GPU-time-weighted provider reliability |
| Provider latency | GPU-quantity-weighted advertised provider latency |
| Average wait | Start time minus arrival, averaged over scheduled jobs |
| Average providers | Provider allocations per scheduled job |
| Total cost | Integer micro-dollar allocation cost over job durations |
| Scheduling latency | CPU time per scheduling attempt, including unsuccessful queue retries |
| Throughput | Submitted jobs / experiment wall time |

The fragmentation metric measures provider-level external fragmentation. It
does not model rack-internal memory fragmentation or network topology bandwidth.

## Reproduce

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/cme_scheduler_experiment 10000 42
```

The command emits CSV so results can be loaded directly into a spreadsheet or
plotting tool.

## Recorded baseline

Recorded July 28, 2026 on the same Apple Silicon development machine documented
in [BENCHMARKS.md](BENCHMARKS.md), Release build, 10,000 jobs, seed 42:

| Policy | Accepted | Utilization | Fragmentation | Reliability | Provider latency | Wait | Providers | Cost (µ$) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Cheapest | 91.88% | 69.04% | 65.23% | 94.40% | 76 µs | 145.92 ms | 1.63 | 96,685,257 |
| Lowest latency | 93.62% | 70.95% | 71.80% | 94.33% | 69 µs | 126.17 ms | 1.63 | 102,320,672 |
| Highest reliability | 92.80% | 70.20% | 67.29% | 94.65% | 73 µs | 137.99 ms | 1.63 | 99,596,907 |
| Best fit | 92.88% | 70.10% | 64.09% | 94.45% | 74 µs | 132.04 ms | 1.51 | 98,760,123 |
| Balanced utilization | 93.09% | 70.25% | 68.36% | 94.41% | 73 µs | 125.39 ms | 1.53 | 99,831,680 |

These results describe one synthetic distribution, not universal policy
rankings. The generator deliberately makes price, latency, reliability, and
capacity compete so each policy has a measurable objective.

The same policy runner also accepts the Alibaba v2023 historical production
GPU trace. That mode is documented separately in
[REAL_DATA.md](REAL_DATA.md), including which fields are observed and which are
unavailable in the source.

## Interpretation

- Cheapest saved roughly 5.5% versus lowest-latency, but accepted fewer jobs and
  increased provider latency.
- Lowest-latency achieved the best acceptance and lowest provider latency at the
  highest total cost.
- Highest-reliability produced the best reliability score without becoming the
  most expensive policy.
- Best-fit produced the lowest fragmentation and fewest providers per job.
- Balanced utilization produced competitive acceptance and the lowest average
  wait in this run.

The policy framework is intentionally extensible. A new policy must define a
stable candidate ordering and run against the same workload and metric code.
