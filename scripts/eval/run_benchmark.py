"""Automated benchmark runner for synthetic and RCAEval RE3-OB suites.

Invokes the compiled C++20 `rca_engine` binary exclusively via subprocess argument
lists (shell=False). Never touches `.env` or PostgreSQL directly from Python.
"""

from __future__ import annotations

import argparse
import json
import subprocess
from pathlib import Path
from typing import Any

from scripts.eval.metrics import compute_suite_metrics, render_markdown_report


def _validate_binary(binary: Path) -> Path:
    resolved = binary.resolve()
    if not resolved.is_file():
        raise FileNotFoundError(f"rca_engine binary not found: {resolved}")
    return resolved


def _run_cli(binary: Path, args: list[str], allow_nonzero: bool = False) -> subprocess.CompletedProcess[str]:
    proc = subprocess.run(
        [str(binary), *args],
        capture_output=True,
        text=True,
        shell=False,
        check=False,
    )
    if proc.returncode != 0 and not allow_nonzero:
        raise RuntimeError(
            f"Command failed ({proc.returncode}): {binary.name} {' '.join(args)}\n"
            f"STDERR: {proc.stderr.strip()}\nSTDOUT: {proc.stdout.strip()[:500]}"
        )
    return proc


def _discover_bundles(root_dir: Path) -> list[Path]:
    if not root_dir.is_dir():
        return []
    dirs = [
        p for p in sorted(root_dir.iterdir())
        if p.is_dir() and (p / "incident.json").is_file()
    ]
    return dirs


def _record_from_report(
    inc: dict[str, Any],
    rep: dict[str, Any],
) -> dict[str, Any]:
    gt = inc.get("ground_truth") or {}
    return {
        "incident_id": inc["incident_id"],
        "source": inc.get("source", ""),
        "fault_type": gt.get("fault_type", gt.get("fault_code", "unknown")),
        "ground_truth_service": gt.get("root_cause_service", ""),
        "predicted_service": rep.get("root_cause_service", ""),
        "verified": bool(rep.get("verified", False)),
        "citation_precision": float(rep.get("citation_precision", 0.0)),
        "hallucinated_ids": rep.get("hallucinated_ids") or [],
        "retry_count": int(rep.get("retry_count", 0)),
        "total_tool_calls": int(rep.get("total_tool_calls", 0)),
        "raw_log_count": int(inc.get("raw_log_count", 0)),
        "dedup_cluster_count": int(inc.get("dedup_cluster_count", 0)),
        "total_prompt_tokens": int(rep.get("total_prompt_tokens", 0)),
        "total_completion_tokens": int(rep.get("total_completion_tokens", 0)),
        "total_cost_usd": float(rep.get("total_cost_usd", 0.0)),
        "total_latency_ms": int(rep.get("total_latency_ms", 0)),
    }


def _collect_from_db(binary: Path, source: str, limit: int) -> list[dict[str, Any]]:
    proc = _run_cli(binary, ["--list-incidents", "--source", source])
    incidents = json.loads(proc.stdout)
    if limit > 0:
        incidents = incidents[:limit]

    records: list[dict[str, Any]] = []
    for inc in incidents:
        rep_proc = _run_cli(binary, ["--report", inc["incident_id"]], allow_nonzero=True)
        if rep_proc.returncode != 0:
            continue
        payload = json.loads(rep_proc.stdout)
        rep = payload.get("report")
        if rep:
            records.append(_record_from_report(inc, rep))
    return records


def _run_suite_live_or_dry(
    binary: Path,
    source: str,
    bundle_dir: Path,
    limit: int,
    resume: bool,
    dry_run: bool,
) -> list[dict[str, Any]]:
    bundles = _discover_bundles(bundle_dir)
    if limit > 0:
        bundles = bundles[:limit]
    if not bundles:
        return []

    records: list[dict[str, Any]] = []
    for bdir in bundles:
        inc_meta = json.loads((bdir / "incident.json").read_text(encoding="utf-8"))
        gt_path = bdir / "ground_truth.json"
        gt = json.loads(gt_path.read_text(encoding="utf-8")) if gt_path.is_file() else {}
        inc_id = inc_meta["incident_id"]

        ingest_proc = _run_cli(binary, ["--ingest", str(bdir)])
        ingest_stats = json.loads(ingest_proc.stdout)

        if dry_run:
            records.append(
                {
                    "incident_id": inc_id,
                    "source": source,
                    "fault_type": gt.get("fault_type", gt.get("fault_code", "unknown")),
                    "ground_truth_service": gt.get("root_cause_service", ""),
                    "predicted_service": "",
                    "verified": False,
                    "citation_precision": 0.0,
                    "hallucinated_ids": [],
                    "retry_count": 0,
                    "total_tool_calls": 0,
                    "raw_log_count": int(ingest_stats.get("raw_log_count", 0)),
                    "dedup_cluster_count": int(ingest_stats.get("cluster_count", 0)),
                    "total_prompt_tokens": 0,
                    "total_completion_tokens": 0,
                    "total_cost_usd": 0.0,
                    "total_latency_ms": int(ingest_stats.get("total_ms", 0)),
                }
            )
            continue

        if resume:
            check = _run_cli(binary, ["--report", inc_id], allow_nonzero=True)
            if check.returncode == 0:
                payload = json.loads(check.stdout)
                rep = payload.get("report")
                if rep:
                    inc_obj = dict(inc_meta)
                    inc_obj["ground_truth"] = gt
                    inc_obj["dedup_cluster_count"] = ingest_stats.get("cluster_count", 0)
                    records.append(_record_from_report(inc_obj, rep))
                    continue

        inv_proc = _run_cli(binary, ["--investigate", inc_id], allow_nonzero=True)
        if not inv_proc.stdout.strip():
            raise RuntimeError(
                f"--investigate failed for {inc_id}: {inv_proc.stderr.strip()}"
            )
        rep = json.loads(inv_proc.stdout)
        inc_obj = dict(inc_meta)
        inc_obj["ground_truth"] = gt
        inc_obj["dedup_cluster_count"] = ingest_stats.get("cluster_count", 0)
        records.append(_record_from_report(inc_obj, rep))

    return records


def main() -> int:
    parser = argparse.ArgumentParser(description="Run RCA benchmark suite and generate Markdown report.")
    parser.add_argument("--suite", choices=("synthetic", "re3_ob", "all"), default="all")
    parser.add_argument("--binary", type=Path, default=Path("./build/debug/rca_engine"))
    parser.add_argument("--synthetic-dir", type=Path, default=Path("data/synthetic"))
    parser.add_argument("--re3-dir", type=Path, default=Path("data/rcaeval/bundles"))
    parser.add_argument("--limit", type=int, default=0, help="Optional max incidents per suite (0 = all)")
    parser.add_argument("--resume", action="store_true", help="Reuse existing persisted RCA reports")
    parser.add_argument("--dry-run", action="store_true", help="Ingest + measure compression only ($0 LLM)")
    parser.add_argument("--from-db", action="store_true", help="Render report from persisted DB reports ($0 LLM)")
    parser.add_argument("--output-md", type=Path, default=Path("docs/benchmark_report.md"))
    parser.add_argument("--output-json", type=Path, default=Path("docs/benchmark_results.json"))
    args = parser.parse_args()

    binary = _validate_binary(args.binary)

    suites_to_run: list[tuple[str, str, Path]] = []
    if args.suite in ("synthetic", "all"):
        suites_to_run.append(("synthetic", "synthetic", args.synthetic_dir))
    if args.suite in ("re3_ob", "all"):
        suites_to_run.append(("re3_ob", "rcaeval_re3_ob", args.re3_dir))

    summaries: dict[str, dict[str, Any]] = {}
    for suite_label, source, bdir in suites_to_run:
        if args.from_db:
            recs = _collect_from_db(binary, source, args.limit)
        else:
            recs = _run_suite_live_or_dry(binary, source, bdir, args.limit, args.resume, args.dry_run)
        summaries[suite_label] = compute_suite_metrics(recs)

    mode = "from-db" if args.from_db else ("dry-run" if args.dry_run else "live")
    metadata = {"mode": mode, "suites": list(summaries.keys())}
    md = render_markdown_report(summaries, metadata)

    args.output_md.parent.mkdir(parents=True, exist_ok=True)
    args.output_json.parent.mkdir(parents=True, exist_ok=True)
    args.output_md.write_text(md, encoding="utf-8")
    args.output_json.write_text(
        json.dumps({"metadata": metadata, "suites": summaries}, indent=2) + "\n",
        encoding="utf-8",
    )

    print(md)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
