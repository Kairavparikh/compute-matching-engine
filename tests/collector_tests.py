#!/usr/bin/env python3

from __future__ import annotations

import importlib.util
from pathlib import Path
import sys
import unittest


ROOT = Path(__file__).resolve().parents[1]
SCRIPTS = ROOT / "scripts"
sys.path.insert(0, str(SCRIPTS))

import collect_aws_gpu_prices as aws
import collect_google_gpu_prices as google
from sign_inventory import create_envelope


class GoogleCollectorTests(unittest.TestCase):
    def test_extracts_gpu_sku_regions_and_micros(self) -> None:
        skus = [
            {
                "skuId": "GPU-1",
                "description": "NVIDIA H100 GPU running in Americas",
                "category": {"resourceGroup": "GPU", "usageType": "OnDemand"},
                "serviceRegions": ["us-east1", "us-west1"],
                "pricingInfo": [
                    {
                        "effectiveTime": "2026-07-01T00:00:00Z",
                        "pricingExpression": {
                            "usageUnit": "h",
                            "tieredRates": [
                                {
                                    "startUsageAmount": 0,
                                    "unitPrice": {
                                        "units": "3",
                                        "nanos": 500_000_000,
                                    },
                                }
                            ],
                        },
                    }
                ],
            },
            {
                "skuId": "CPU-1",
                "description": "CPU",
                "category": {"resourceGroup": "CPU", "usageType": "OnDemand"},
            },
        ]
        rows = google.rows_from_skus(skus, 1_800_000_000_000)
        self.assertEqual(len(rows), 2)
        self.assertEqual(rows[0][2], "H100")
        self.assertEqual(rows[0][4], "USD")
        self.assertEqual(rows[0][5], 3_500_000)

    def test_collect_discovers_compute_service(self) -> None:
        def fetch(url: str) -> dict:
            if url.startswith("https://cloudbilling.googleapis.com/v1/services?"):
                return {
                    "services": [
                        {
                            "name": "services/compute",
                            "displayName": "Compute Engine",
                        }
                    ]
                }
            self.assertIn("services/compute/skus", url)
            return {"skus": []}

        self.assertEqual(google.collect("key", fetch, 123), [])


class AwsCollectorTests(unittest.TestCase):
    def test_gpu_inventory_comes_from_ec2_metadata(self) -> None:
        def call(arguments: list[str]) -> dict:
            if arguments[1] == "describe-instance-type-offerings":
                return {
                    "InstanceTypeOfferings": [
                        {"InstanceType": "p5.48xlarge"}
                    ]
                }
            return {
                "InstanceTypes": [
                    {
                        "InstanceType": "p5.48xlarge",
                        "GpuInfo": {
                            "Gpus": [{"Name": "NVIDIA H100", "Count": 8}]
                        },
                    }
                ]
            }

        self.assertEqual(
            aws.gpu_instance_types("us-east-1", call),
            [("p5.48xlarge", "H100", 8)],
        )

    def test_parses_ondemand_hourly_price(self) -> None:
        offer = {
            "product": {"sku": "SKU1"},
            "terms": {
                "OnDemand": {
                    "term": {
                        "effectiveDate": "2026-07-01T00:00:00Z",
                        "priceDimensions": {
                            "dimension": {
                                "unit": "Hrs",
                                "pricePerUnit": {"USD": "98.32"},
                            }
                        },
                    }
                }
            },
        }
        result = aws.ondemand_price(
            "p5.48xlarge",
            "us-east-1",
            lambda _: {"PriceList": [offer]},
        )
        self.assertIsNotNone(result)
        assert result is not None
        self.assertEqual(result[0], "SKU1")
        self.assertEqual(result[1], 98.32)


class SigningTests(unittest.TestCase):
    def test_envelope_is_deterministic_for_fixed_inputs(self) -> None:
        body = (
            "resource_id,gpu_type,quantity,region,price_micros,latency_us,"
            "reliability_bps,nvlink,infiniband,rack,fault_domain\n"
            "one,H100,8,us-east-1,0,50,9900,1,1,rack,zone\n"
        )
        envelope = create_envelope(
            body,
            "issuer",
            "primary",
            "secret-at-least-16",
            1_000,
            5_000,
            "0123456789abcdef",
        )
        self.assertIn("expires_at_ms=6000\n", envelope)
        self.assertIn("key_id=primary\n", envelope)
        self.assertIn("signature=", envelope)
        self.assertTrue(envelope.endswith(body))


if __name__ == "__main__":
    unittest.main()
