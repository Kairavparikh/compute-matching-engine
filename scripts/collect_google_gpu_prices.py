#!/usr/bin/env python3
"""Collect timestamped public Google Cloud on-demand GPU SKU prices."""

from __future__ import annotations

import argparse
import csv
from datetime import datetime
import json
import os
import sys
import time
from typing import Any, Callable, Iterable
from urllib.parse import urlencode
from urllib.error import HTTPError, URLError
from urllib.request import urlopen


CATALOG_HEADER = (
    "source",
    "sku",
    "gpu_type",
    "region",
    "currency",
    "price_micros_per_gpu_hour",
    "effective_at_ms",
    "collected_at_ms",
)


def canonical_gpu_type(description: str) -> str | None:
    normalized = description.upper()
    candidates = (
        ("GB200", "GB200"),
        ("B200", "B200"),
        ("H200", "H200"),
        ("H100", "H100"),
        ("A100 80GB", "A100-80GB"),
        ("A100 80 GB", "A100-80GB"),
        ("A100", "A100"),
        ("L4", "L4"),
        ("T4", "T4"),
        ("V100", "V100"),
        ("P100", "P100"),
        ("P4", "P4"),
        ("K80", "K80"),
    )
    for token, result in candidates:
        if token in normalized:
            return result
    return None


def timestamp_ms(value: str) -> int:
    return int(datetime.fromisoformat(value.replace("Z", "+00:00")).timestamp() * 1000)


def unit_price_micros(pricing: dict[str, Any]) -> int | None:
    expression = pricing.get("pricingExpression", {})
    usage_unit = str(expression.get("usageUnit", "")).lower()
    if usage_unit not in {"h", "hr", "hour"}:
        return None
    rates = expression.get("tieredRates", [])
    if not rates:
        return None
    zero_tier = next(
        (rate for rate in rates if float(rate.get("startUsageAmount", 0)) == 0),
        rates[0],
    )
    money = zero_tier.get("unitPrice", {})
    units = int(money.get("units", "0"))
    nanos = int(money.get("nanos", 0))
    micros = units * 1_000_000 + round(nanos / 1_000)
    return micros if micros > 0 else None


def rows_from_skus(
    skus: Iterable[dict[str, Any]],
    collected_at_ms: int,
) -> list[tuple[object, ...]]:
    rows: list[tuple[object, ...]] = []
    for sku in skus:
        category = sku.get("category", {})
        if category.get("resourceGroup") != "GPU":
            continue
        if category.get("usageType") != "OnDemand":
            continue
        gpu_type = canonical_gpu_type(str(sku.get("description", "")))
        pricing_versions = sku.get("pricingInfo", [])
        if gpu_type is None or not pricing_versions:
            continue
        pricing = pricing_versions[-1]
        price = unit_price_micros(pricing)
        effective = pricing.get("effectiveTime")
        if price is None or not effective:
            continue
        for region in sorted(set(sku.get("serviceRegions", []))):
            if not region:
                continue
            rows.append(
                (
                    "google-cloud-catalog",
                    sku["skuId"],
                    gpu_type,
                    region,
                    "USD",
                    price,
                    timestamp_ms(effective),
                    collected_at_ms,
                )
            )
    return rows


def fetch_json(url: str) -> dict[str, Any]:
    try:
        with urlopen(url, timeout=30) as response:
            return json.load(response)
    except HTTPError as error:
        raise RuntimeError(f"catalog API returned HTTP {error.code}") from None
    except URLError as error:
        raise RuntimeError(f"catalog API network failure: {error.reason}") from None


def paginated(
    base_url: str,
    api_key: str,
    fetch: Callable[[str], dict[str, Any]] = fetch_json,
) -> Iterable[dict[str, Any]]:
    token = ""
    while True:
        query = {"key": api_key, "pageSize": 5000}
        if token:
            query["pageToken"] = token
        page = fetch(base_url + "?" + urlencode(query))
        yield page
        token = str(page.get("nextPageToken", ""))
        if not token:
            return


def collect(
    api_key: str,
    fetch: Callable[[str], dict[str, Any]] = fetch_json,
    collected_at_ms: int | None = None,
) -> list[tuple[object, ...]]:
    collected = collected_at_ms or int(time.time() * 1000)
    service_pages = paginated(
        "https://cloudbilling.googleapis.com/v1/services", api_key, fetch
    )
    compute_service = None
    for page in service_pages:
        for service in page.get("services", []):
            if service.get("displayName") == "Compute Engine":
                compute_service = service["name"]
                break
        if compute_service:
            break
    if compute_service is None:
        raise RuntimeError("Compute Engine service was not found in catalog")

    skus: list[dict[str, Any]] = []
    for page in paginated(
        f"https://cloudbilling.googleapis.com/v1/{compute_service}/skus",
        api_key,
        fetch,
    ):
        skus.extend(page.get("skus", []))
    return rows_from_skus(skus, collected)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", help="write CSV to this path instead of stdout")
    args = parser.parse_args()
    api_key = os.environ.get("GOOGLE_CLOUD_API_KEY", "")
    if not api_key:
        print("GOOGLE_CLOUD_API_KEY is required", file=sys.stderr)
        return 2
    try:
        rows = collect(api_key)
    except Exception as error:
        print(f"Google catalog collection failed: {error}", file=sys.stderr)
        return 1
    output = open(args.output, "w", newline="", encoding="utf-8") if args.output else sys.stdout
    try:
        writer = csv.writer(output, lineterminator="\n")
        writer.writerow(CATALOG_HEADER)
        writer.writerows(rows)
    finally:
        if args.output:
            output.close()
    print(f"collected source=google-cloud-catalog quotes={len(rows)}", file=sys.stderr)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
