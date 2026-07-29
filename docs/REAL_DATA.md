# Real Data and Provenance

The scheduler supports two deliberately separate data modes:

1. deterministic synthetic data for controlled, repeatable comparisons;
2. historical production data imported from Alibaba's public GPU cluster trace.

The second mode is real operational information, but it is not a live feed.
The experiment prints the selected source, capacity unit, provider/job counts,
and whether price and region values are observed or assumed to standard error.

## Alibaba GPU trace v2023

The official
[Alibaba clusterdata repository](https://github.com/alibaba/clusterdata/tree/master/cluster-trace-gpu-v2023)
describes a heterogeneous production cluster and task trace used for the
USENIX ATC 2023 fragmentation study. CME directly reads its node and pod CSV
schemas.

Download the small official CSV subset and replay it:

```bash
./scripts/fetch_alibaba_gpu_v2023.sh
./build/cme_scheduler_experiment --alibaba-v2023 \
  data/alibaba-gpu-v2023/openb_node_list_gpu_node.csv \
  data/alibaba-gpu-v2023/openb_pod_list_gpuspec33.csv
```

To run an explicitly assumed price of 2.75 currency units per whole GPU-hour,
pass `2750000` as the final argument. With no argument, cost is reported as
zero because the source contains no price:

```bash
./build/cme_scheduler_experiment --alibaba-v2023 \
  data/alibaba-gpu-v2023/openb_node_list_gpu_node.csv \
  data/alibaba-gpu-v2023/openb_pod_list_gpuspec33.csv 2750000
```

## Field mapping

| CME field | Alibaba source | Treatment |
| --- | --- | --- |
| Provider GPU type | node `model` | Observed |
| Provider capacity | node `gpu` | Observed, scaled to milli-GPU |
| Job quantity | pod `num_gpu`, `gpu_milli` | Observed in milli-GPU |
| Acceptable GPU types | pod `gpu_spec` | All pipe-separated types retained |
| Arrival | pod `creation_time` | Observed, normalized to first arrival |
| Duration | `deletion_time - creation_time` | Derived from observed timestamps |
| Priority | pod `qos` | Declared mapping: LS=3, Burstable=2, BE=1 |
| Price | unavailable | Zero or explicit CLI assumption |
| Region | unavailable | Explicit `unknown` assumption |
| Provider latency | unavailable | Unknown/zero |
| Provider reliability | unavailable | Unknown; neutral value used internally |

CPU-only tasks are skipped because this engine allocates GPUs. Fractional
GPU-sharing requests are preserved by representing both capacity and demand in
milli-GPU units. A pod without `gpu_spec` may use any model; a pipe-separated
specification retains every accepted model.

## What “live” would require

A live system needs authenticated provider inventory updates and a timestamped
price catalog adapter. Cloud catalog APIs can supply public SKU pricing, but
they do not report a provider's currently allocatable GPUs, and they require
careful SKU-to-GPU normalization. Production capacity would come from provider
agents or provider APIs with freshness, signature, and failure semantics.

CME therefore does not label historical traces or catalog prices as live
availability. Authenticated provider snapshots and timestamped public-price
collectors are implemented separately in [LIVE_DATA.md](LIVE_DATA.md). That
boundary keeps benchmark claims reproducible and avoids turning missing
operational fields into invented data.
