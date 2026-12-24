"""Pure metric computation and Markdown report rendering for RCA benchmarks."""

from __future__ import annotations

import math
from collections import defaultdict
from datetime import datetime, timezone
from typing import Any


def normalize_service_name(name: str | None) -> str:
    if not name:
        return ""
    return name.strip().lower().replace("_", "-")


def percentile(values: list[float], p: float) -> float:
    """Compute linear-interpolated percentile p in [0, 100]."""
    if not values:
        return 0.0
    xs = sorted(values)
    if len(xs) == 1:
        return float(xs[0])
    rank = (p / 100.0) * (len(xs) - 1)
    lo = int(math.floor(rank))
    hi = int(math.ceil(rank))
    if lo == hi:
        return float(xs[lo])
    frac = rank - lo
    return float(xs[lo] + frac * (xs[hi] - xs[lo]))


def evaluate_record(record: dict[str, Any]) -> dict[str, Any]:
    gt_svc = normalize_service_name(record.get("ground_truth_service"))
    pred_svc = normalize_service_name(record.get("predicted_service"))
    top1_hit = bool(gt_svc and pred_svc and gt_svc == pred_svc)

    raw_logs = int(record.get("raw_log_count", 0) or 0)
    clusters = int(record.get("dedup_cluster_count", 0) or 0)
    compression = (raw_logs / clusters) if clusters > 0 else 0.0

    prompt_tok = int(record.get("total_prompt_tokens", 0) or 0)
    comp_tok = int(record.get("total_completion_tokens", 0) or 0)
    total_tok = prompt_tok + comp_tok
    hallucinated = record.get("hallucinated_ids") or []

    enriched = dict(record)
    enriched["top1_hit"] = top1_hit
    enriched["compression_ratio"] = round(compression, 2)
    enriched["total_tokens"] = total_tok
    enriched["zero_hallucinations"] = len(hallucinated) == 0
    return enriched


def compute_suite_metrics(records: list[dict[str, Any]]) -> dict[str, Any]:
    evaluated = [evaluate_record(r) for r in records]
    n = len(evaluated)
    if n == 0:
        return {
            "count": 0,
            "top1_hits": 0,
            "top1_accuracy": 0.0,
            "verified_count": 0,
            "verified_rate": 0.0,
            "mean_citation_precision": 0.0,
            "zero_hallucination_rate": 0.0,
            "retry_rate": 0.0,
            "avg_compression_ratio": 0.0,
            "avg_raw_logs": 0.0,
            "avg_clusters": 0.0,
            "latency_p50_ms": 0.0,
            "latency_p95_ms": 0.0,
            "avg_tool_calls": 0.0,
            "max_tool_calls": 0,
            "avg_prompt_tokens": 0.0,
            "avg_completion_tokens": 0.0,
            "avg_total_tokens": 0.0,
            "avg_cost_usd": 0.0,
            "total_cost_usd": 0.0,
            "by_fault_type": {},
            "records": [],
        }

    top1_hits = sum(1 for r in evaluated if r["top1_hit"])
    verified_count = sum(1 for r in evaluated if r.get("verified"))
    zero_hall = sum(1 for r in evaluated if r["zero_hallucinations"])
    retries = sum(1 for r in evaluated if int(r.get("retry_count", 0) or 0) >= 1)

    latencies = [float(r.get("total_latency_ms", 0) or 0) for r in evaluated]
    tool_calls = [int(r.get("total_tool_calls", 0) or 0) for r in evaluated]
    total_cost = sum(float(r.get("total_cost_usd", 0.0) or 0.0) for r in evaluated)

    by_fault: dict[str, list[dict[str, Any]]] = defaultdict(list)
    for r in evaluated:
        ft = str(r.get("fault_type") or "unknown")
        by_fault[ft].append(r)

    fault_breakdown: dict[str, dict[str, Any]] = {}
    for ft, grp in sorted(by_fault.items()):
        gn = len(grp)
        fault_breakdown[ft] = {
            "count": gn,
            "top1_hits": sum(1 for r in grp if r["top1_hit"]),
            "top1_accuracy": sum(1 for r in grp if r["top1_hit"]) / gn,
            "verified_rate": sum(1 for r in grp if r.get("verified")) / gn,
            "mean_citation_precision": sum(float(r.get("citation_precision", 0.0) or 0.0) for r in grp) / gn,
            "avg_cost_usd": sum(float(r.get("total_cost_usd", 0.0) or 0.0) for r in grp) / gn,
        }

    return {
        "count": n,
        "top1_hits": top1_hits,
        "top1_accuracy": top1_hits / n,
        "verified_count": verified_count,
        "verified_rate": verified_count / n,
        "mean_citation_precision": sum(float(r.get("citation_precision", 0.0) or 0.0) for r in evaluated) / n,
        "zero_hallucination_rate": zero_hall / n,
        "retry_rate": retries / n,
        "avg_compression_ratio": sum(float(r["compression_ratio"]) for r in evaluated) / n,
        "avg_raw_logs": sum(int(r.get("raw_log_count", 0) or 0) for r in evaluated) / n,
        "avg_clusters": sum(int(r.get("dedup_cluster_count", 0) or 0) for r in evaluated) / n,
        "latency_p50_ms": percentile(latencies, 50.0),
        "latency_p95_ms": percentile(latencies, 95.0),
        "avg_tool_calls": sum(tool_calls) / n,
        "max_tool_calls": max(tool_calls),
        "avg_prompt_tokens": sum(int(r.get("total_prompt_tokens", 0) or 0) for r in evaluated) / n,
        "avg_completion_tokens": sum(int(r.get("total_completion_tokens", 0) or 0) for r in evaluated) / n,
        "avg_total_tokens": sum(int(r["total_tokens"]) for r in evaluated) / n,
        "avg_cost_usd": total_cost / n,
        "total_cost_usd": total_cost,
        "by_fault_type": fault_breakdown,
        "records": evaluated,
    }


def render_markdown_report(
    suite_summaries: dict[str, dict[str, Any]],
    metadata: dict[str, Any] | None = None,
) -> str:
    now_str = datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    meta = metadata or {}
    lines: list[str] = [
        "# Cognitive SRE RCA Engine — Benchmark Report",
        "",
        f"- **Generated (UTC):** `{now_str}`",
        f"- **Mode:** `{meta.get('mode', 'live')}`",
    ]
    if meta.get("suites"):
        lines.append(f"- **Suites Evaluated:** `{', '.join(meta['suites'])}`")
    lines.append("")

    # Overall Summary Table
    lines.extend([
        "## 1. Suite Summary Metrics",
        "",
        "| Suite | N | Top-1 Accuracy | Verified Rate | Mean Citation Precision | Zero Hallucination | Retry Rate | Avg Compression | p50 Latency | p95 Latency | Avg Tool Calls | Avg Tokens | Avg Cost (USD) | Total Cost (USD) |",
        "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|",
    ])

    for suite_name, s in suite_summaries.items():
        if s["count"] == 0:
            lines.append(f"| `{suite_name}` | 0 | — | — | — | — | — | — | — | — | — | — | — | — |")
            continue
        lines.append(
            f"| `{suite_name}` | {s['count']} "
            f"| {s['top1_hits']}/{s['count']} ({s['top1_accuracy'] * 100:.1f}%) "
            f"| {s['verified_count']}/{s['count']} ({s['verified_rate'] * 100:.1f}%) "
            f"| {s['mean_citation_precision']:.3f} "
            f"| {s['zero_hallucination_rate'] * 100:.1f}% "
            f"| {s['retry_rate'] * 100:.1f}% "
            f"| {s['avg_compression_ratio']:.1f}x ({s['avg_raw_logs']:.0f} -> {s['avg_clusters']:.1f}) "
            f"| {s['latency_p50_ms'] / 1000.0:.2f}s "
            f"| {s['latency_p95_ms'] / 1000.0:.2f}s "
            f"| {s['avg_tool_calls']:.2f} (max {s['max_tool_calls']}) "
            f"| {s['avg_total_tokens']:.0f} "
            f"| ${s['avg_cost_usd']:.5f} "
            f"| ${s['total_cost_usd']:.5f} |"
        )
    lines.append("")

    # Breakdown by Fault Type
    lines.extend(["## 2. Breakdown by Fault Type", ""])
    any_fault = False
    for suite_name, s in suite_summaries.items():
        if not s["by_fault_type"]:
            continue
        any_fault = True
        lines.extend([
            f"### `{suite_name}`",
            "",
            "| Fault Type | N | Top-1 Accuracy | Verified Rate | Mean Citation Precision | Avg Cost (USD) |",
            "|---|---:|---:|---:|---:|---:|",
        ])
        for ft, fs in s["by_fault_type"].items():
            lines.append(
                f"| `{ft}` | {fs['count']} "
                f"| {fs['top1_hits']}/{fs['count']} ({fs['top1_accuracy'] * 100:.1f}%) "
                f"| {fs['verified_rate'] * 100:.1f}% "
                f"| {fs['mean_citation_precision']:.3f} "
                f"| ${fs['avg_cost_usd']:.5f} |"
            )
        lines.append("")
    if not any_fault:
        lines.extend(["_No evaluated records._", ""])

    # Per-Incident Results
    lines.extend([
        "## 3. Per-Incident Results",
        "",
        "| Suite | Incident ID | Fault Type | Ground Truth | Predicted | Top-1 | Verified | Precision | Calls | Retries | Logs -> Clusters | Latency | Tokens | Cost (USD) |",
        "|---|---|---|---|---|---:|---:|---:|---:|---:|---|---:|---:|---:|",
    ])
    failures: list[dict[str, Any]] = []
    for suite_name, s in suite_summaries.items():
        for r in s["records"]:
            top1_mark = "PASS" if r["top1_hit"] else "MISS"
            ver_mark = "PASS" if r.get("verified") else "FAIL"
            lines.append(
                f"| `{suite_name}` | `{r['incident_id']}` | `{r.get('fault_type', '')}` "
                f"| `{r.get('ground_truth_service', '')}` | `{r.get('predicted_service', '')}` "
                f"| {top1_mark} | {ver_mark} | {float(r.get('citation_precision', 0.0)):.3f} "
                f"| {int(r.get('total_tool_calls', 0))} | {int(r.get('retry_count', 0))} "
                f"| {int(r.get('raw_log_count', 0))} -> {int(r.get('dedup_cluster_count', 0))} "
                f"| {float(r.get('total_latency_ms', 0)) / 1000.0:.2f}s "
                f"| {int(r.get('total_tokens', 0))} "
                f"| ${float(r.get('total_cost_usd', 0.0)):.5f} |"
            )
            if not r["top1_hit"] or not r.get("verified"):
                failures.append(r)
    lines.append("")

    # Failure Analysis
    lines.extend(["## 4. Failure & Verification Error Analysis", ""])
    if not failures:
        lines.append("All evaluated incidents achieved Top-1 match and 100% deterministic verification.")
    else:
        for f in failures:
            hall = f.get("hallucinated_ids") or []
            lines.append(
                f"- **`{f['incident_id']}`** (`{f.get('fault_type', '')}`): "
                f"expected `{f.get('ground_truth_service', '')}`, predicted `{f.get('predicted_service', '')}`, "
                f"verified=`{f.get('verified', False)}`, hallucinated_ids=`{hall}`."
            )
    lines.append("")
    return "\n".join(lines)
