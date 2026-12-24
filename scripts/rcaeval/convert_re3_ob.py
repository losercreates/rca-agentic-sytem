"""Unified converter: RCAEval RE3-OB (CSV/JSON or Parquet) -> BundleLoader format."""

from __future__ import annotations

import argparse
import csv
import json
import math
import random
import statistics
import tempfile
from datetime import datetime, timedelta, timezone
from pathlib import Path
from typing import Any

from scripts.rcaeval.common import (
    CaseIdentity,
    FAULT_DESCRIPTIONS,
    ensure_within_base,
    finite_float,
    infer_metric_unit,
    iso_ts,
    label_free_sample_logs,
    label_free_sample_spans,
    normalize_parent_span_id,
    normalize_severity,
    parse_case_identity,
    parse_timestamp,
    safe_extract_zip,
    split_metric_column,
)


def _read_parquet_rows(path: Path) -> list[dict[str, Any]]:
    try:
        import pyarrow.parquet as pq  # type: ignore[import-not-found]
    except ImportError as exc:
        raise RuntimeError(
            f"Reading {path.name} requires pyarrow. Run with: "
            "uv run --with pyarrow python3 -m scripts.rcaeval.convert_re3_ob ..."
        ) from exc
    table = pq.read_table(path)
    return table.to_pylist()


def _read_csv_rows(path: Path) -> list[dict[str, Any]]:
    with path.open("r", encoding="utf-8", errors="replace", newline="") as f:
        reader = csv.DictReader(f)
        return list(reader)


def _find_case_dirs(input_dir: Path) -> list[tuple[Path, CaseIdentity]]:
    cases: list[tuple[Path, CaseIdentity]] = []
    seen: set[str] = set()
    for marker_name in ("inject_time.txt", "metrics.json", "metrics.csv", "metrics.parquet"):
        for marker in sorted(input_dir.rglob(marker_name)):
            case_dir = marker.parent
            ident = parse_case_identity(case_dir)
            if ident is None or ident.case_key in seen:
                continue
            seen.add(ident.case_key)
            cases.append((case_dir, ident))
    cases.sort(key=lambda pair: pair[1].case_key)
    return cases


def _pick_first_key(row: dict[str, Any], candidates: tuple[str, ...]) -> Any:
    for key in candidates:
        if key in row and row[key] is not None:
            return row[key]
    lower_map = {k.lower(): v for k, v in row.items()}
    for key in candidates:
        val = lower_map.get(key.lower())
        if val is not None:
            return val
    return None


def _load_inject_time(case_dir: Path) -> datetime | None:
    p = case_dir / "inject_time.txt"
    if not p.is_file():
        return None
    text = p.read_text(encoding="utf-8", errors="replace").strip()
    return parse_timestamp(text)


def _load_logs(
    case_dir: Path,
    ident: CaseIdentity,
    win_start: datetime | None,
    win_end: datetime | None,
    max_logs: int,
    rng: random.Random,
) -> list[dict[str, Any]]:
    rows: list[dict[str, Any]] = []
    if (case_dir / "logs.parquet").is_file():
        rows = _read_parquet_rows(case_dir / "logs.parquet")
    elif (case_dir / "logs.csv").is_file():
        rows = _read_csv_rows(case_dir / "logs.csv")
    else:
        return []

    parsed: list[dict[str, Any]] = []
    for idx, r in enumerate(rows, start=1):
        ts = parse_timestamp(_pick_first_key(r, ("timestamp", "ts", "time", "datetime", "@timestamp")))
        if ts is None:
            continue
        if win_start and ts < win_start:
            continue
        if win_end and ts > win_end:
            continue
        raw_svc = _pick_first_key(r, ("container_name", "service", "serviceName", "pod", "app", "component"))
        service = str(raw_svc).strip().lower() if raw_svc is not None else "unknown"
        if not service:
            service = "unknown"
        raw_msg = _pick_first_key(r, ("message", "msg", "log", "body", "content"))
        message = str(raw_msg).strip() if raw_msg is not None else ""
        if not message:
            continue
        raw_sev = _pick_first_key(r, ("severity", "level", "log_level", "sev"))
        severity = normalize_severity(raw_sev, message)
        raw_trace = _pick_first_key(r, ("trace_id", "traceID", "traceId"))
        raw_span = _pick_first_key(r, ("span_id", "spanID", "spanId"))
        trace_id = (
            f"tr_re3_{ident.case_hash}_{raw_trace}"
            if raw_trace not in (None, "", "nan", "None", "null")
            else None
        )
        span_id = (
            f"span_re3_{ident.case_hash}_{raw_span}"
            if raw_span not in (None, "", "nan", "None", "null")
            else None
        )
        parsed.append(
            {
                "log_id": f"log_re3_{ident.case_hash}_{idx:05d}",
                "incident_id": ident.incident_id,
                "ts": iso_ts(ts),
                "service": service,
                "severity": severity,
                "trace_id": trace_id,
                "span_id": span_id,
                "host": service,
                "message": message[:4000],
                "attributes": {},
            }
        )

    return label_free_sample_logs(parsed, max_logs, rng)


def _load_traces(
    case_dir: Path,
    ident: CaseIdentity,
    win_start: datetime | None,
    win_end: datetime | None,
    max_spans: int,
    rng: random.Random,
) -> list[dict[str, Any]]:
    rows: list[dict[str, Any]] = []
    if (case_dir / "traces.parquet").is_file():
        rows = _read_parquet_rows(case_dir / "traces.parquet")
    elif (case_dir / "traces.csv").is_file():
        rows = _read_csv_rows(case_dir / "traces.csv")
    else:
        return []

    parsed: list[dict[str, Any]] = []
    for idx, r in enumerate(rows, start=1):
        ts = parse_timestamp(
            _pick_first_key(r, ("startTimeMillis", "startTime", "timestamp", "start_ts", "time"))
        )
        if ts is None:
            continue
        if win_start and ts < win_start:
            continue
        if win_end and ts > win_end:
            continue

        raw_trace = _pick_first_key(r, ("traceID", "trace_id", "traceId"))
        raw_span = _pick_first_key(r, ("spanID", "span_id", "spanId"))
        trace_id = f"tr_re3_{ident.case_hash}_{raw_trace}" if raw_trace else f"tr_re3_{ident.case_hash}_{idx:05d}"
        span_id = f"span_re3_{ident.case_hash}_{raw_span}" if raw_span else f"span_re3_{ident.case_hash}_{idx:05d}"
        parent_raw = normalize_parent_span_id(
            _pick_first_key(r, ("parentSpanID", "parent_span_id", "parentSpanId"))
        )
        parent_span_id = f"span_re3_{ident.case_hash}_{parent_raw}" if parent_raw else None

        raw_svc = _pick_first_key(r, ("serviceName", "service", "svc", "component"))
        service = str(raw_svc).strip().lower() if raw_svc else "unknown"
        raw_op = _pick_first_key(r, ("operationName", "operation_name", "operation", "name", "method"))
        op = str(raw_op).strip() if raw_op else "unknown"

        dur_raw = finite_float(_pick_first_key(r, ("duration_ms", "duration", "latency_ms", "latency")))
        duration_ms = max(0.0, dur_raw) if dur_raw is not None else 0.0
        # Jaeger traces commonly encode duration in microseconds when values > 100,000
        if "duration_ms" not in r and duration_ms > 100_000.0:
            duration_ms /= 1000.0

        status_raw = _pick_first_key(r, ("statusCode", "status_code", "status", "grpc_status", "http_status"))
        status_code = str(status_raw).strip() if status_raw not in (None, "", "nan", "None") else "OK"
        err_flag_raw = _pick_first_key(r, ("is_error", "error"))
        err_msg_raw = _pick_first_key(r, ("error_message", "errorMessage", "message"))

        is_error = False
        if isinstance(err_flag_raw, bool):
            is_error = err_flag_raw
        elif err_flag_raw is not None and str(err_flag_raw).strip().lower() in {"true", "1", "yes"}:
            is_error = True
        elif status_code.upper() not in {"OK", "0", "200", "201", "204", "UNSET"}:
            try:
                code_num = int(float(status_code))
                is_error = code_num >= 400 or (1 <= code_num <= 16)
            except ValueError:
                is_error = True

        parsed.append(
            {
                "span_id": span_id,
                "incident_id": ident.incident_id,
                "trace_id": trace_id,
                "parent_span_id": parent_span_id,
                "service": service,
                "operation_name": op[:200],
                "start_ts": iso_ts(ts),
                "duration_ms": round(duration_ms, 3),
                "status_code": status_code[:40],
                "is_error": is_error,
                "error_message": str(err_msg_raw)[:500] if err_msg_raw not in (None, "", "nan", "None") else None,
                "tags": {},
            }
        )

    # Deduplicate span_ids cleanly if raw trace data contains repeated spans
    deduped: list[dict[str, Any]] = []
    seen_spans: set[str] = set()
    for sp in parsed:
        if sp["span_id"] in seen_spans:
            continue
        seen_spans.add(sp["span_id"])
        deduped.append(sp)

    return label_free_sample_spans(deduped, max_spans, rng)


def _extract_raw_metric_series(case_dir: Path) -> dict[str, list[tuple[datetime, float]]]:
    """Read metrics from metrics.parquet, metrics.csv, or metrics.json into {col: [(ts, val)]}."""
    series: dict[str, list[tuple[datetime, float]]] = {}

    if (case_dir / "metrics.parquet").is_file() or (case_dir / "metrics.csv").is_file():
        rows = (
            _read_parquet_rows(case_dir / "metrics.parquet")
            if (case_dir / "metrics.parquet").is_file()
            else _read_csv_rows(case_dir / "metrics.csv")
        )
        for r in rows:
            ts = parse_timestamp(_pick_first_key(r, ("time", "timestamp", "ts")))
            if ts is None:
                continue
            for k, v in r.items():
                if k.lower() in {"time", "timestamp", "ts"}:
                    continue
                fv = finite_float(v)
                if fv is None:
                    continue
                series.setdefault(k, []).append((ts, fv))
        return series

    json_path = case_dir / "metrics.json"
    if not json_path.is_file():
        return series

    data = json.loads(json_path.read_text(encoding="utf-8", errors="replace"))
    if not isinstance(data, dict):
        return series

    # Case A: tabular dict {"time": [...], "svc_metric": [...]}
    time_arr = data.get("time") or data.get("timestamp")
    if isinstance(time_arr, list):
        times = [parse_timestamp(t) for t in time_arr]
        for k, vals in data.items():
            if k in {"time", "timestamp"} or not isinstance(vals, list):
                continue
            for ts, raw_v in zip(times, vals):
                if ts is None:
                    continue
                fv = finite_float(raw_v)
                if fv is not None:
                    series.setdefault(k, []).append((ts, fv))
        return series

    # Case B: Prometheus-style dict {"svc_metric": [[unix_ts, val], ...]}
    for k, pts in data.items():
        if not isinstance(pts, list):
            continue
        for item in pts:
            if isinstance(item, (list, tuple)) and len(item) >= 2:
                ts = parse_timestamp(item[0])
                fv = finite_float(item[1])
                if ts is not None and fv is not None:
                    series.setdefault(k, []).append((ts, fv))
    return series


def _load_metrics(
    case_dir: Path,
    ident: CaseIdentity,
    inject_time: datetime | None,
    win_start: datetime | None,
    win_end: datetime | None,
    metric_step_sec: int,
    max_metrics: int,
) -> list[dict[str, Any]]:
    raw_series = _extract_raw_metric_series(case_dir)
    if not raw_series:
        return []

    rows: list[dict[str, Any]] = []
    for col, points in sorted(raw_series.items()):
        service, metric_name = split_metric_column(col)
        unit = infer_metric_unit(metric_name)

        # Window filter and downsample per bucket
        bucketed: dict[int, tuple[datetime, float]] = {}
        baseline_vals: list[float] = []
        for ts, val in points:
            if win_start and ts < win_start:
                continue
            if win_end and ts > win_end:
                continue
            if inject_time and ts < inject_time:
                baseline_vals.append(val)
            b = int(ts.timestamp()) // max(1, metric_step_sec)
            bucketed[b] = (ts, val)

        mean = statistics.fmean(baseline_vals) if baseline_vals else 0.0
        stdev = statistics.pstdev(baseline_vals) if len(baseline_vals) >= 2 else 0.0

        for _, (ts, val) in sorted(bucketed.items()):
            is_anom = False
            if inject_time is None or ts >= inject_time:
                if stdev > 1e-9:
                    is_anom = abs(val - mean) / stdev >= 3.0
                elif baseline_vals and abs(val - mean) > max(1.0, abs(mean) * 0.5):
                    is_anom = True
            minute_bucket = int(ts.timestamp()) // 60
            svc_short = service.replace("-", "_")
            metric_short = "".join(c if c.isalnum() or c == "_" else "_" for c in metric_name)
            mw_id = f"mw_re3_{ident.case_hash}_{svc_short}_{metric_short}_{minute_bucket}"
            rows.append(
                {
                    "ts": iso_ts(ts),
                    "service": service,
                    "metric_name": metric_name,
                    "value": round(val, 4),
                    "unit": unit,
                    "is_anomaly": str(is_anom).lower(),
                    "metric_window_id": mw_id,
                }
            )

    if len(rows) > max_metrics:
        # Prioritize anomalous samples first (label-free), then uniform downsample
        anoms = [r for r in rows if r["is_anomaly"] == "true"]
        normals = [r for r in rows if r["is_anomaly"] != "true"]
        if len(anoms) >= max_metrics:
            step = len(anoms) / max_metrics
            rows = [anoms[int(i * step)] for i in range(max_metrics)]
        else:
            need = max_metrics - len(anoms)
            step = len(normals) / max(1, need)
            sampled = [normals[int(i * step)] for i in range(min(need, len(normals)))]
            rows = anoms + sampled

    rows.sort(key=lambda r: (r["ts"], r["service"], r["metric_name"]))
    return rows


def convert_case(
    case_dir: Path,
    ident: CaseIdentity,
    output_dir: Path,
    window_before_sec: int,
    window_after_sec: int,
    max_logs: int,
    max_spans: int,
    max_metrics: int,
    metric_step_sec: int,
    seed: int,
) -> dict[str, Any]:
    rng = random.Random(f"{seed}:{ident.case_key}")
    inject_time = _load_inject_time(case_dir)
    win_start = (inject_time - timedelta(seconds=window_before_sec)) if inject_time else None
    win_end = (inject_time + timedelta(seconds=window_after_sec)) if inject_time else None

    logs = _load_logs(case_dir, ident, win_start, win_end, max_logs, rng)
    traces = _load_traces(case_dir, ident, win_start, win_end, max_spans, rng)
    metrics = _load_metrics(case_dir, ident, inject_time, win_start, win_end, metric_step_sec, max_metrics)

    # Derive window bounds if inject_time.txt was absent
    all_ts: list[str] = (
        [r["ts"] for r in logs] + [t["start_ts"] for t in traces] + [m["ts"] for m in metrics]
    )
    if all_ts:
        eff_start = iso_ts(win_start) if win_start else min(all_ts)
        eff_end = iso_ts(win_end) if win_end else max(all_ts)
    else:
        now = datetime.now(timezone.utc)
        eff_start = iso_ts(now - timedelta(minutes=10))
        eff_end = iso_ts(now)
    eff_fault = iso_ts(inject_time) if inject_time else eff_start

    services = sorted(
        {r["service"] for r in logs}
        | {t["service"] for t in traces}
        | {m["service"] for m in metrics}
    )

    bundle_dir = ensure_within_base(output_dir, output_dir / ident.case_key)
    bundle_dir.mkdir(parents=True, exist_ok=True)

    incident_meta = {
        "incident_id": ident.incident_id,
        "source": "rcaeval_re3_ob",
        "scenario_name": ident.case_key,
        "title": f"RCAEval RE3-OB: {ident.service} ({ident.fault_code}, instance {ident.instance_id})",
        "severity": "SEV1",
        "fault_started_at": eff_fault,
        "window_start": eff_start,
        "window_end": eff_end,
        "affected_services": services,
        "raw_log_count": len(logs),
    }

    ground_truth = {
        "incident_id": ident.incident_id,
        "scenario_id": ident.case_key,
        "dataset": "RCAEval RE3-OB",
        "root_cause_service": ident.service,
        "fault_type": ident.fault_code,
        "fault_code": ident.fault_code,
        "instance_id": ident.instance_id,
        "inject_time": eff_fault,
        "root_cause_summary": FAULT_DESCRIPTIONS.get(
            ident.fault_code, f"Code-level fault {ident.fault_code} in {ident.service}"
        ),
    }

    (bundle_dir / "incident.json").write_text(json.dumps(incident_meta, indent=2) + "\n", encoding="utf-8")
    (bundle_dir / "ground_truth.json").write_text(json.dumps(ground_truth, indent=2) + "\n", encoding="utf-8")

    with (bundle_dir / "logs.jsonl").open("w", encoding="utf-8") as f:
        for row in logs:
            f.write(json.dumps(row) + "\n")

    with (bundle_dir / "traces.jsonl").open("w", encoding="utf-8") as f:
        for row in traces:
            f.write(json.dumps(row) + "\n")

    # RE3-OB does not include deploy telemetry; write empty deploys.jsonl per BundleLoader contract.
    (bundle_dir / "deploys.jsonl").write_text("", encoding="utf-8")

    with (bundle_dir / "metrics.csv").open("w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(
            f,
            fieldnames=["ts", "service", "metric_name", "value", "unit", "is_anomaly", "metric_window_id"],
            lineterminator="\n",
        )
        writer.writeheader()
        writer.writerows(metrics)

    return {
        "case_key": ident.case_key,
        "incident_id": ident.incident_id,
        "root_cause_service": ident.service,
        "fault_type": ident.fault_code,
        "logs": len(logs),
        "metrics": len(metrics),
        "traces": len(traces),
    }


def validate_bundle(bundle_dir: Path) -> None:
    for fname in ("incident.json", "logs.jsonl", "metrics.csv", "traces.jsonl", "deploys.jsonl", "ground_truth.json"):
        fp = bundle_dir / fname
        if not fp.is_file():
            raise AssertionError(f"Missing bundle file: {fp}")
    inc = json.loads((bundle_dir / "incident.json").read_text(encoding="utf-8"))
    if inc.get("source") != "rcaeval_re3_ob":
        raise AssertionError(f"{bundle_dir.name}: unexpected source {inc.get('source')}")
    gt = json.loads((bundle_dir / "ground_truth.json").read_text(encoding="utf-8"))
    if not gt.get("root_cause_service"):
        raise AssertionError(f"{bundle_dir.name}: missing root_cause_service")
    with (bundle_dir / "metrics.csv").open("r", encoding="utf-8") as f:
        header = f.readline().strip()
        if header != "ts,service,metric_name,value,unit,is_anomaly,metric_window_id":
            raise AssertionError(f"{bundle_dir.name}: invalid metrics.csv header: {header}")


def main() -> int:
    parser = argparse.ArgumentParser(description="Convert RCAEval RE3-OB cases into BundleLoader format.")
    parser.add_argument("--input-dir", type=Path, required=True, help="Raw RE3-OB directory or .zip file")
    parser.add_argument("--output-dir", type=Path, default=Path("data/rcaeval/bundles"))
    parser.add_argument("--window-before-sec", type=int, default=300)
    parser.add_argument("--window-after-sec", type=int, default=300)
    parser.add_argument("--max-logs", type=int, default=1800)
    parser.add_argument("--max-spans", type=int, default=1500)
    parser.add_argument("--max-metrics", type=int, default=2000)
    parser.add_argument("--metric-step-sec", type=int, default=10)
    parser.add_argument("--seed", type=int, default=42)
    parser.add_argument("--limit", type=int, default=0, help="Optional max number of cases (0 = all)")
    parser.add_argument("--validate", action="store_true")
    args = parser.parse_args()

    input_path = args.input_dir.resolve()
    output_dir = args.output_dir.resolve()
    output_dir.mkdir(parents=True, exist_ok=True)

    if input_path.is_file() and input_path.suffix.lower() == ".zip":
        with tempfile.TemporaryDirectory(prefix="re3_ob_") as tmp:
            tmp_dir = Path(tmp)
            safe_extract_zip(input_path, tmp_dir)
            cases = _find_case_dirs(tmp_dir)
            if args.limit > 0:
                cases = cases[: args.limit]
            summaries = []
            for cdir, ident in cases:
                s = convert_case(
                    cdir, ident, output_dir, args.window_before_sec, args.window_after_sec,
                    args.max_logs, args.max_spans, args.max_metrics, args.metric_step_sec, args.seed,
                )
                if args.validate:
                    validate_bundle(output_dir / ident.case_key)
                summaries.append(s)
    elif input_path.is_dir():
        cases = _find_case_dirs(input_path)
        if args.limit > 0:
            cases = cases[: args.limit]
        summaries = []
        for cdir, ident in cases:
            s = convert_case(
                cdir, ident, output_dir, args.window_before_sec, args.window_after_sec,
                args.max_logs, args.max_spans, args.max_metrics, args.metric_step_sec, args.seed,
            )
            if args.validate:
                validate_bundle(output_dir / ident.case_key)
            summaries.append(s)
    else:
        raise FileNotFoundError(f"Input path not found: {input_path}")

    print(json.dumps({"converted": len(summaries), "cases": summaries}, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
