"""Offline unit tests for RCAEval RE3-OB conversion and safety guards."""

from __future__ import annotations

import csv
import json
import tempfile
import unittest
import zipfile
from pathlib import Path

from scripts.rcaeval.common import (
    normalize_severity,
    parse_case_identity,
    safe_extract_zip,
    split_metric_column,
)
from scripts.rcaeval.convert_re3_ob import convert_case, validate_bundle


def _create_mini_re3_case(root: Path, case_name: str, inject_unix: int = 1700000600) -> Path:
    cdir = root / case_name
    cdir.mkdir(parents=True, exist_ok=True)
    (cdir / "inject_time.txt").write_text(f"{inject_unix}\n", encoding="utf-8")

    # logs.csv with normal info + code-level exception stack trace
    with (cdir / "logs.csv").open("w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=["timestamp", "container_name", "message"])
        w.writeheader()
        for i in range(10):
            w.writerow({
                "timestamp": inject_unix - 120 + i * 10,
                "container_name": "frontend",
                "message": f"GET /product/{i} 200 OK",
            })
        w.writerow({
            "timestamp": inject_unix + 15,
            "container_name": "cartservice",
            "message": "Unhandled Exception: NullReferenceException in GetCart\n  at CartService.GetCart()",
        })

    # traces.csv with microsecond durations & gRPC error code
    with (cdir / "traces.csv").open("w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(
            f,
            fieldnames=["traceID", "spanID", "parentSpanID", "serviceName", "operationName", "startTimeMillis", "duration", "statusCode"],
        )
        w.writeheader()
        w.writerow({
            "traceID": "t1",
            "spanID": "s1",
            "parentSpanID": "0",
            "serviceName": "frontend",
            "operationName": "GET /cart",
            "startTimeMillis": (inject_unix + 15) * 1000,
            "duration": 250000,  # 250ms in us
            "statusCode": "500",
        })
        w.writerow({
            "traceID": "t1",
            "spanID": "s2",
            "parentSpanID": "s1",
            "serviceName": "cartservice",
            "operationName": "/hipstershop.CartService/GetCart",
            "startTimeMillis": (inject_unix + 15) * 1000,
            "duration": 240000,
            "statusCode": "13",
        })

    # metrics.json with Prometheus-style [ts, val] pairs + NaN sample to verify filtering
    metrics = {
        "cartservice_cpu": [
            [inject_unix - 60, 10.0],
            [inject_unix - 50, 11.0],
            [inject_unix - 40, 10.5],
            [inject_unix + 10, float("nan")],
            [inject_unix + 20, 88.0],
        ],
        "frontend_latency_ms": [
            [inject_unix - 60, 20.0],
            [inject_unix - 50, 21.0],
            [inject_unix + 20, 240.0],
        ],
    }
    (cdir / "metrics.json").write_text(json.dumps(metrics), encoding="utf-8")
    return cdir


class Re3ObAdapterTest(unittest.TestCase):
    def test_parses_flat_and_nested_case_names(self) -> None:
        ident_flat = parse_case_identity(Path("/data/re3ob_cartservice_f1_1"))
        self.assertIsNotNone(ident_flat)
        assert ident_flat is not None
        self.assertEqual(ident_flat.service, "cartservice")
        self.assertEqual(ident_flat.fault_code, "f1")
        self.assertEqual(ident_flat.instance_id, "1")

        ident_nested = parse_case_identity(Path("/data/checkoutservice_f5/2"))
        self.assertIsNotNone(ident_nested)
        assert ident_nested is not None
        self.assertEqual(ident_nested.service, "checkoutservice")
        self.assertEqual(ident_nested.fault_code, "f5")
        self.assertEqual(ident_nested.instance_id, "2")

    def test_severity_and_metric_column_normalization(self) -> None:
        self.assertEqual(normalize_severity(None, "Traceback (most recent call last):"), "ERROR")
        self.assertEqual(normalize_severity("warning", "retrying call"), "WARN")
        self.assertEqual(split_metric_column("productcatalogservice_cpu"), ("productcatalogservice", "cpu"))
        self.assertEqual(split_metric_column("redis-cart_mem"), ("redis-cart", "mem"))

    def test_converts_mini_case_and_filters_non_finite_metrics(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            raw_root = tmp_path / "raw"
            out_root = tmp_path / "bundles"
            cdir = _create_mini_re3_case(raw_root, "re3ob_cartservice_f1_1")
            ident = parse_case_identity(cdir)
            assert ident is not None

            summary = convert_case(cdir, ident, out_root, 300, 300, 1800, 1500, 2000, 10, 42)
            bundle_dir = out_root / ident.case_key
            validate_bundle(bundle_dir)

            self.assertEqual(summary["root_cause_service"], "cartservice")
            self.assertEqual(summary["logs"], 11)
            self.assertEqual(summary["traces"], 2)
            # NaN value must have been dropped (5 - 1 + 3 = 7)
            self.assertEqual(summary["metrics"], 7)

            logs = [json.loads(line) for line in (bundle_dir / "logs.jsonl").read_text(encoding="utf-8").splitlines()]
            self.assertTrue(any(r["severity"] == "ERROR" and r["service"] == "cartservice" for r in logs))

            traces = [json.loads(line) for line in (bundle_dir / "traces.jsonl").read_text(encoding="utf-8").splitlines()]
            root_span = [t for t in traces if t["parent_span_id"] is None][0]
            self.assertAlmostEqual(root_span["duration_ms"], 250.0, places=2)
            self.assertTrue(root_span["is_error"])

            # deploys.jsonl must exist and be empty
            self.assertEqual((bundle_dir / "deploys.jsonl").read_text(encoding="utf-8"), "")

    def test_zip_slip_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            zpath = tmp_path / "evil.zip"
            with zipfile.ZipFile(zpath, "w") as zf:
                zf.writestr("../../escaped.txt", "boom")
            with self.assertRaises(ValueError):
                safe_extract_zip(zpath, tmp_path / "extract")


if __name__ == "__main__":
    unittest.main()
