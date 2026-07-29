#!/usr/bin/env python3
"""Collect timestamped AWS EC2 on-demand blended per-GPU prices."""

from __future__ import annotations

import argparse
import csv
import json
import subprocess
import sys
import time
from typing import Any, Callable, Iterable

from collect_google_gpu_prices import CATALOG_HEADER, canonical_gpu_type, timestamp_ms


def aws_json(arguments: list[str]) -> dict[str, Any]:
    completed = subprocess.run(
        ["aws", *arguments, "--output", "json"],
        check=True,
        capture_output=True,
        text=True,
    )
    return json.loads(completed.stdout)


def batches(values: list[str], size: int = 100) -> Iterable[list[str]]:
    for start in range(0, len(values), size):
        yield values[start : start + size]


def gpu_instance_types(
    region: str,
    call: Callable[[list[str]], dict[str, Any]] = aws_json,
) -> list[tuple[str, str, int]]:
    offerings = call(
        [
            "ec2",
            "describe-instance-type-offerings",
            "--region",
            region,
            "--location-type",
            "region",
            "--filters",
            f"Name=location,Values={region}",
        ]
    )
    names = sorted(
        {
            offering["InstanceType"]
            for offering in offerings.get("InstanceTypeOfferings", [])
        }
    )
    result: list[tuple[str, str, int]] = []
    for group in batches(names):
        response = call(
            [
                "ec2",
                "describe-instance-types",
                "--region",
                region,
                "--instance-types",
                *group,
            ]
        )
        for instance in response.get("InstanceTypes", []):
            gpus = instance.get("GpuInfo", {}).get("Gpus", [])
            if len(gpus) != 1:
                continue
            gpu_type = canonical_gpu_type(str(gpus[0].get("Name", "")))
            count = int(gpus[0].get("Count", 0))
            if gpu_type and count > 0:
                result.append((instance["InstanceType"], gpu_type, count))
    return result


def ondemand_price(
    instance_type: str,
    region: str,
    call: Callable[[list[str]], dict[str, Any]] = aws_json,
) -> tuple[str, float, int] | None:
    response = call(
        [
            "pricing",
            "get-products",
            "--region",
            "us-east-1",
            "--service-code",
            "AmazonEC2",
            "--filters",
            f"Type=TERM_MATCH,Field=instanceType,Value={instance_type}",
            f"Type=TERM_MATCH,Field=regionCode,Value={region}",
            "Type=TERM_MATCH,Field=operatingSystem,Value=Linux",
            "Type=TERM_MATCH,Field=tenancy,Value=Shared",
            "Type=TERM_MATCH,Field=preInstalledSw,Value=NA",
            "Type=TERM_MATCH,Field=capacitystatus,Value=Used",
        ]
    )
    candidates: list[tuple[str, float, int]] = []
    for encoded in response.get("PriceList", []):
        offer = json.loads(encoded) if isinstance(encoded, str) else encoded
        product = offer.get("product", {})
        sku = product.get("sku")
        for term in offer.get("terms", {}).get("OnDemand", {}).values():
            effective = term.get("effectiveDate")
            for dimension in term.get("priceDimensions", {}).values():
                if dimension.get("unit") != "Hrs":
                    continue
                usd = float(dimension.get("pricePerUnit", {}).get("USD", "0"))
                if sku and effective and usd > 0:
                    candidates.append((sku, usd, timestamp_ms(effective)))
    return min(candidates, key=lambda item: item[1]) if candidates else None


def collect(
    regions: list[str],
    call: Callable[[list[str]], dict[str, Any]] = aws_json,
    collected_at_ms: int | None = None,
) -> list[tuple[object, ...]]:
    collected = collected_at_ms or int(time.time() * 1000)
    rows: list[tuple[object, ...]] = []
    for region in regions:
        for instance_type, gpu_type, gpu_count in gpu_instance_types(region, call):
            quote = ondemand_price(instance_type, region, call)
            if quote is None:
                continue
            sku, instance_price, effective = quote
            per_gpu_micros = round(instance_price * 1_000_000 / gpu_count)
            rows.append(
                (
                    "aws-ec2-ondemand-blended",
                    f"{sku}:{instance_type}",
                    gpu_type,
                    region,
                    "USD",
                    per_gpu_micros,
                    effective,
                    collected,
                )
            )
    return rows


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--regions",
        nargs="+",
        default=["us-east-1", "us-west-2"],
    )
    parser.add_argument("--output", help="write CSV to this path instead of stdout")
    args = parser.parse_args()
    try:
        rows = collect(args.regions)
    except FileNotFoundError:
        print("AWS CLI is required and was not found", file=sys.stderr)
        return 2
    except subprocess.CalledProcessError as error:
        message = error.stderr.strip() if error.stderr else str(error)
        print(f"AWS catalog collection failed: {message}", file=sys.stderr)
        return 1
    except Exception as error:
        print(f"AWS catalog collection failed: {error}", file=sys.stderr)
        return 1
    output = open(args.output, "w", newline="", encoding="utf-8") if args.output else sys.stdout
    try:
        writer = csv.writer(output, lineterminator="\n")
        writer.writerow(CATALOG_HEADER)
        writer.writerows(rows)
    finally:
        if args.output:
            output.close()
    print(f"collected source=aws-ec2 quotes={len(rows)}", file=sys.stderr)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
