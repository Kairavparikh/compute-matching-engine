# Architecture

## Goals and invariants

The Phase 1 engine optimizes for correctness, deterministic behavior, and a
small auditable core. Every mutation has a single linearization point under the
engine's exclusive lock.

The following invariants must always hold:

- A provider ID and a job ID are globally unique.
- `available + reserved` capacity is conserved across matching, cancellation,
  and expiration unless inventory is explicitly updated.
- A rejected match never changes provider capacity.
- Allocation order is deterministic: ascending price, then provider ID.
- A provider with reserved capacity cannot be removed or moved to another
  `(GPU type, region)` market.
- Every live reservation has exactly one expiration entry. Stale heap entries
  from cancellation are ignored safely.

## Data flow

```text
Job
 |
 v
validate --> expire due reservations --> locate market
                                          |
                                          v
                              cheapest single provider?
                                   /             \
                                 yes              no
                                  |                |
                                  |       split allowed? -- no --> reject
                                  |                |
                                  |          cheapest-first plan
                                  |                |
                                  +-------+--------+
                                          |
                                cost overflow check
                                          |
                             atomic capacity commit
                                          |
                         reservation map + expiry heap
```

## Data structures

| Concern | Structure | Complexity |
| --- | --- | --- |
| Provider lookup | `unordered_map<ProviderId, ProviderState>` | average O(1) |
| Market lookup | `map<MarketKey, set<Quote>>` | O(log M) |
| Price ordering | `set<(price, provider ID)>` | O(log P) update |
| Reservation lookup | `unordered_map<JobId, Reservation>` | average O(1) |
| Reservation expiry | min-heap | O(log R) per expiry |

Matching scans an eligible market in price order. It is O(P) in the worst case,
but exits early when a single provider can satisfy the request.

## Concurrency model

`std::shared_mutex` gives concurrent read-only queries and serializes mutations.
This makes capacity commits atomic and easy to reason about. The benchmark's
thread sweep intentionally exposes lock contention so a later sharded design can
be compared against measured Phase 1 behavior.

Potential Phase 2 changes:

1. Partition markets into independent lock domains.
2. Use a command queue per partition for deterministic writes.
3. Add object pools or arenas for allocation plans and reservations.
4. Introduce a dedicated expiry worker with a monotonic timer.
5. Measure before considering lock-free ingress.

## Determinism

Wall-clock time is injected into mutation calls. Replay starts from a zero
steady-clock time point and advances only through explicit `ADVANCE` commands.
Prices are integer micro-dollars. Hash-map iteration is never used for matching
order, and query snapshots are sorted by stable IDs before being returned.

## Failure behavior

API mutations return `false` for invalid provider operations. Job submission
returns a typed `MatchStatus`. Capacity planning completes before the commit,
including total-cost overflow validation, so rejection is transactional.
