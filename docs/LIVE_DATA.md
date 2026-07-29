# Live Data Boundary

CME now accepts current provider capacity and public cloud pricing without
conflating the two:

```text
provider agent -> signed capacity snapshot --+
                                             +-> exact GPU/region join -> engine
cloud catalog -> timestamped price snapshot -+
```

A cloud catalog says what a SKU costs. It does not prove that a GPU is currently
allocatable. Only an authenticated provider snapshot creates inventory.

## Provider inventory protocol

`CME-INVENTORY-V1` is a short-lived text envelope containing:

- issuer and signing-key identifiers;
- issued and expiration timestamps in Unix milliseconds;
- a cryptographically random nonce;
- an HMAC-SHA256 signature over all metadata and the exact CSV body;
- one or more provider resource rows.

The verifier performs constant-time signature comparison, validates the expected
issuer and key ID, limits lifetime to five minutes, permits only bounded clock
skew, caps documents at 16 MiB, validates every resource, and optionally rejects
reused issuer/nonce pairs.
`InventoryReplayGuard` is mutex-protected for an in-process service.
`CME_NONCE_LEDGER` enables a persistent ledger for the single-process CLI.

Create an example snapshot:

```bash
export CME_PROVIDER_HMAC_KEY='development-only-secret'
./scripts/sign_inventory.py \
  examples/provider_inventory.csv /tmp/provider.snapshot \
  --issuer provider-a \
  --key-id primary-2026 \
  --ttl-ms 120000
```

Verify it:

```bash
export CME_EXPECTED_ISSUER='provider-a'
export CME_EXPECTED_KEY_ID='primary-2026'
export CME_NONCE_LEDGER='/var/lib/cme/provider-nonces.csv'
./build/cme_live_data verify /tmp/provider.snapshot
```

The same verifier accepts standard input, so an HTTPS response can be validated
without treating transport success as authentication:

```bash
curl --fail --silent --show-error https://provider.example/inventory \
  | ./build/cme_live_data verify -
```

TLS validates the server and protects transport. The envelope signature
authenticates the publisher and survives storage or forwarding. In production,
shared keys should be at least 256 random bits and belong in a secret manager,
provider agents should run with minimal
privileges, and key rotation changes both `key_id` and the verifier's selected
secret. Do not place secrets in repository files, command arguments, URLs, or
shell history.

The CSV body is:

```text
resource_id,gpu_type,quantity,region,price_micros,latency_us,reliability_bps,nvlink,infiniband,rack,fault_domain
```

`resource_id` is scoped to the issuer. CME derives the numeric provider ID from
`issuer/resource_id`, so providers cannot collide by choosing the same local
resource name.

## Google Cloud public GPU prices

The collector uses the official
[Cloud Billing Catalog API](https://docs.cloud.google.com/billing/docs/reference/rest/v1/services.skus/list).
Google documents that the endpoint lists publicly available SKUs, regions, and
pricing versions; when no time range is supplied, the returned latest pricing
may be up to 12 hours old.

Enable the Cloud Billing API, create a restricted API key, then run:

```bash
export GOOGLE_CLOUD_API_KEY='restricted-api-key'
./scripts/collect_google_gpu_prices.py \
  --output data/google-gpu-prices.csv
```

The collector discovers the Compute Engine service, follows pagination, keeps
on-demand `resourceGroup=GPU` hourly SKUs, normalizes GPU names, records the
catalog effective timestamp, and adds the local collection timestamp. API keys
are not written to output or error messages.

Google accelerator-optimized machine types can include GPU cost in the machine
price. The collector intentionally consumes only explicit GPU resource SKUs; it
does not manufacture a per-GPU price from unrelated machine, CPU, RAM, disk, or
network SKUs.

## AWS EC2 public GPU prices

The collector uses authenticated AWS APIs:

- EC2 `DescribeInstanceTypeOfferings` and `DescribeInstanceTypes` identify GPU
  instance types, GPU models, and GPU counts in each requested region;
- Price List `GetProducts` supplies current Linux, shared-tenancy, on-demand
  instance prices.

AWS documents the
[Price List Query API](https://docs.aws.amazon.com/awsaccountbilling/latest/aboutv2/using-price-list-query-api.html)
and also publishes
[bulk price files](https://docs.aws.amazon.com/awsaccountbilling/latest/aboutv2/using-the-aws-price-list-bulk-api.html).
The query collector avoids downloading the full EC2 bulk catalog.

Configure normal AWS CLI credentials with least-privilege access to the
read-only EC2 describe operations and `pricing:GetProducts`, then run:

```bash
./scripts/collect_aws_gpu_prices.py \
  --regions us-east-1 us-west-2 \
  --output data/aws-gpu-prices.csv
```

An EC2 GPU instance price includes its CPUs, memory, and other bundled
resources. CME labels AWS results `aws-ec2-ondemand-blended` and divides the
whole on-demand instance price by its observed GPU count. This is a blended
per-GPU scheduling comparison, not a claim that AWS bills the GPU separately.
Instance-type offerings indicate that a type is offered in a region; they are
not allocatable-capacity reports.

## Normalized price catalog

Both collectors emit:

```text
source,sku,gpu_type,region,currency,price_micros_per_gpu_hour,effective_at_ms,collected_at_ms
```

The loader validates every row, rejects duplicate source/SKU/region identities,
and accepts only positive prices with collection timestamps at or after their
effective timestamps. The CLI rejects any quote collected more than 24 hours
ago or implausibly in the future.

Price enrichment uses an exact `(gpu_type, region)` join and the cheapest
current USD quote within one catalog source. If two cloud sources match the same
provider, enrichment rejects the ambiguity and requires the operator to select
the provider-specific catalog. Signed non-zero provider prices remain
authoritative by default. This prevents a cloud catalog from silently
overriding a provider's own advertised rate.

## Live scheduling replay

Use an authenticated snapshot, a normalized job arrival file, and optionally a
fresh price catalog:

```bash
./build/cme_scheduler_experiment \
  --live /tmp/provider.snapshot \
  examples/scheduler_jobs.csv \
  data/google-gpu-prices.csv
```

All five schedulers receive the exact same verified inventory and workload.
The command reports the issuer, signing key, issue time, provider/job counts,
and number of catalog prices applied before emitting metrics.

## Production boundary

This milestone provides authenticated data ingestion, not a control-plane
server. A production deployment still needs mTLS termination, authorization
policy, atomic distributed nonce storage, rate limits, audit logs, durable
inventory replication, leader fencing, health monitoring, incident response,
and provider-agent rollout/rotation procedures. Those controls belong around
the verifier; they must not be inferred from a successful catalog fetch.
