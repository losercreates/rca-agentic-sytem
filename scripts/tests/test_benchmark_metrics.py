"""Offline unit tests for benchmark metric computation and Markdown report rendering."""

from __future__ import annotations

import unittest

from scripts.eval.metrics import compute_suite_metrics, percentile, render_markdown_report


class BenchmarkMetricsTest(unittest.TestCase):
    def test_percentile_linear_interpolation(self) -> None:
        self.assertEqual(percentile([], 50), 0.0)
        self.assertEqual(percentile([100.0], 95), 100.0)
        self.assertAlmostEqual(percentile([10.0, 20.0, 30.0, 40.0], 50), 25.0)
        self.assertAlmostEqual(percentile([10.0, 20.0, 30.0, 40.0], 95), 38.5)

    def test_compute_suite_metrics_and_markdown(self) -> None:
        records = [
            {
                "incident_id": "inc_1",
                "source": "rcaeval_re3_ob",
                "fault_type": "f1",
                "ground_truth_service": "cartservice",
                "predicted_service": "cartservice",
                "verified": True,
                "citation_precision": 1.0,
                "hallucinated_ids": [],
                "retry_count": 0,
                "total_tool_calls": 4,
                "raw_log_count": 1000,
                "dedup_cluster_count": 10,
                "total_prompt_tokens": 20000,
                "total_completion_tokens": 2000,
                "total_cost_usd": 0.01,
                "total_latency_ms": 10000,
            },
            {
                "incident_id": "inc_2",
                "source": "rcaeval_re3_ob",
                "fault_type": "f2",
                "ground_truth_service": "checkoutservice",
                "predicted_service": "frontend",
                "verified": False,
                "citation_precision": 0.5,
                "hallucinated_ids": ["log_fake"],
                "retry_count": 1,
                "total_tool_calls": 6,
                "raw_log_count": 1200,
                "dedup_cluster_count": 12,
                "total_prompt_tokens": 30000,
                "total_completion_tokens": 3000,
                "total_cost_usd": 0.02,
                "total_latency_ms": 30000,
            },
        ]

        summary = compute_suite_metrics(records)
        self.assertEqual(summary["count"], 2)
        self.assertEqual(summary["top1_hits"], 1)
        self.assertAlmostEqual(summary["top1_accuracy"], 0.5)
        self.assertAlmostEqual(summary["verified_rate"], 0.5)
        self.assertAlmostEqual(summary["mean_citation_precision"], 0.75)
        self.assertAlmostEqual(summary["zero_hallucination_rate"], 0.5)
        self.assertAlmostEqual(summary["retry_rate"], 0.5)
        self.assertAlmostEqual(summary["avg_compression_ratio"], 100.0)
        self.assertAlmostEqual(summary["latency_p50_ms"], 20000.0)
        self.assertEqual(summary["max_tool_calls"], 6)
        self.assertAlmostEqual(summary["total_cost_usd"], 0.03)
        self.assertIn("f1", summary["by_fault_type"])
        self.assertIn("f2", summary["by_fault_type"])

        md = render_markdown_report({"re3_ob": summary}, {"mode": "test", "suites": ["re3_ob"]})
        self.assertIn("## 1. Suite Summary Metrics", md)
        self.assertIn("## 2. Breakdown by Fault Type", md)
        self.assertIn("## 3. Per-Incident Results", md)
        self.assertIn("log_fake", md)


if __name__ == "__main__":
    unittest.main()
