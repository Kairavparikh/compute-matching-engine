#!/usr/bin/env python3
"""Create a short-lived CME inventory envelope signed with HMAC-SHA256."""

from __future__ import annotations

import argparse
import hashlib
import hmac
import os
from pathlib import Path
import secrets
import sys
import time


EXPECTED_HEADER = (
    "resource_id,gpu_type,quantity,region,price_micros,latency_us,"
    "reliability_bps,nvlink,infiniband,rack,fault_domain"
)


def create_envelope(
    body: str,
    issuer: str,
    key_id: str,
    secret: str,
    issued_at_ms: int,
    ttl_ms: int,
    nonce: str,
) -> str:
    if not body.endswith("\n"):
        body += "\n"
    if body.splitlines()[0] != EXPECTED_HEADER:
        raise ValueError("inventory CSV header does not match CME-INVENTORY-V1")
    if any("," in value or "\n" in value or not value for value in (issuer, key_id)):
        raise ValueError("issuer and key ID must be non-empty single tokens")
    if len(nonce) < 16 or "\n" in nonce:
        raise ValueError("nonce must contain at least 16 characters")
    if ttl_ms <= 0 or ttl_ms > 300_000:
        raise ValueError("TTL must be between 1 and 300000 milliseconds")

    metadata = (
        "CME-INVENTORY-V1\n"
        f"issuer={issuer}\n"
        f"key_id={key_id}\n"
        f"issued_at_ms={issued_at_ms}\n"
        f"expires_at_ms={issued_at_ms + ttl_ms}\n"
        f"nonce={nonce}\n"
    )
    canonical = metadata + "\n" + body
    signature = hmac.new(
        secret.encode("utf-8"),
        canonical.encode("utf-8"),
        hashlib.sha256,
    ).hexdigest()
    return metadata + f"signature={signature}\n\n" + body


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("inventory_csv", type=Path)
    parser.add_argument("output_snapshot", type=Path)
    parser.add_argument("--issuer", required=True)
    parser.add_argument("--key-id", required=True)
    parser.add_argument("--ttl-ms", type=int, default=120_000)
    args = parser.parse_args()

    secret = os.environ.get("CME_PROVIDER_HMAC_KEY", "")
    if len(secret.encode("utf-8")) < 16:
        print(
            "CME_PROVIDER_HMAC_KEY must contain at least 16 bytes",
            file=sys.stderr,
        )
        return 2
    body = args.inventory_csv.read_text(encoding="utf-8")
    envelope = create_envelope(
        body=body,
        issuer=args.issuer,
        key_id=args.key_id,
        secret=secret,
        issued_at_ms=int(time.time() * 1000),
        ttl_ms=args.ttl_ms,
        nonce=secrets.token_hex(16),
    )
    args.output_snapshot.write_text(envelope, encoding="utf-8")
    print(
        f"signed issuer={args.issuer} ttl_ms={args.ttl_ms} "
        f"output={args.output_snapshot}",
        file=sys.stderr,
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
