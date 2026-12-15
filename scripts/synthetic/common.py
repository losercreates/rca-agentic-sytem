"""Shared deterministic telemetry primitives for synthetic SRE outage scenarios."""

from __future__ import annotations

import csv
import json
import random
from dataclasses import dataclass, field
from datetime import datetime, timedelta, timezone
from pathlib import Path
from typing import Any

SERVICES: tuple[str, ...] = (
    "edge-proxy",
    "api-gateway",
    "auth-service",
    "order-service",
    "payment-service",
    "inventory-service",
    "notification-service",
    "postgres-primary",
    "redis-cache",
)

BASE_TIME = datetime(2026, 1, 15, 10, 0, 0, tzinfo=timezone.utc)
WINDOW_MINUTES = 30
FAULT_OFFSET_MINUTES = 15


def iso_ts(dt: datetime) -> str:
    return dt.strftime("%Y-%m-%dT%H:%M:%SZ")


def metric_window_id(prefix: str, service: str, metric_name: str, dt: datetime) -> str:
    bucket = int(dt.timestamp()) // 60
    svc_short = service.replace("-", "_")
    return f"mw_{prefix}_{svc_short}_{metric_name}_{bucket}"


@dataclass
class ScenarioBuilder:
    scenario_num: int
    scenario_id: str
    title: str
    severity: str
    rng: random.Random
    logs: list[dict[str, Any]] = field(default_factory=list)
    metrics: list[dict[str, Any]] = field(default_factory=list)
    traces: list[dict[str, Any]] = field(default_factory=list)
    deploys: list[dict[str, Any]] = field(default_factory=list)
    _log_seq: int = 0
    _span_seq: int = 0
    _trace_seq: int = 0
    _deploy_seq: int = 0

    @property
    def prefix(self) -> str:
        return f"{self.scenario_num:02d}"

    @property
    def incident_id(self) -> str:
        return f"inc_syn_{self.scenario_id}"

    @property
    def window_start(self) -> datetime:
        return BASE_TIME

    @property
    def fault_start(self) -> datetime:
        return BASE_TIME + timedelta(minutes=FAULT_OFFSET_MINUTES)

    @property
    def window_end(self) -> datetime:
        return BASE_TIME + timedelta(minutes=WINDOW_MINUTES)

    def next_log_id(self) -> str:
        self._log_seq += 1
        return f"log_{self.prefix}_{self._log_seq:05d}"

    def next_trace_id(self) -> str:
        self._trace_seq += 1
        return f"tr_{self.prefix}_{self._trace_seq:05d}_{self.rng.getrandbits(32):08x}"

    def next_span_id(self) -> str:
        self._span_seq += 1
        return f"span_{self.prefix}_{self._span_seq:05d}"

    def next_deploy_id(self, tag: str) -> str:
        self._deploy_seq += 1
        return f"dep_{self.prefix}_{tag}_{self._deploy_seq:02d}"

    def add_log(
        self,
        ts: datetime,
        service: str,
        severity: str,
        message: str,
        trace_id: str | None = None,
        span_id: str | None = None,
        attributes: dict[str, Any] | None = None,
    ) -> str:
        lid = self.next_log_id()
        pod_idx = self.rng.randint(1, 3)
        self.logs.append(
            {
                "log_id": lid,
                "incident_id": self.incident_id,
                "ts": iso_ts(ts),
                "service": service,
                "severity": severity,
                "trace_id": trace_id,
                "span_id": span_id,
                "host": f"{service}-pod-{pod_idx}",
                "message": message,
                "attributes": attributes or {},
            }
        )
        return lid

    def add_span(
        self,
        trace_id: str,
        parent_span_id: str | None,
        service: str,
        operation_name: str,
        start_ts: datetime,
        duration_ms: float,
        status_code: str = "OK",
        is_error: bool = False,
        error_message: str | None = None,
        tags: dict[str, Any] | None = None,
    ) -> str:
        sid = self.next_span_id()
        self.traces.append(
            {
                "span_id": sid,
                "incident_id": self.incident_id,
                "trace_id": trace_id,
                "parent_span_id": parent_span_id,
                "service": service,
                "operation_name": operation_name,
                "start_ts": iso_ts(start_ts),
                "duration_ms": round(duration_ms, 2),
                "status_code": status_code,
                "is_error": is_error,
                "error_message": error_message,
                "tags": tags or {},
            }
        )
        return sid

    def add_deploy(
        self,
        ts: datetime,
        service: str,
        event_type: str,
        version: str,
        prev_version: str,
        actor: str,
        diff_summary: str,
        tag: str,
    ) -> str:
        did = self.next_deploy_id(tag)
        self.deploys.append(
            {
                "deploy_id": did,
                "incident_id": self.incident_id,
                "ts": iso_ts(ts),
                "service": service,
                "event_type": event_type,
                "version": version,
                "prev_version": prev_version,
                "actor": actor,
                "commit_sha": f"{self.rng.getrandbits(40):010x}",
                "diff_summary": diff_summary,
                "metadata": {},
            }
        )
        return did

    def emit_background_noise(self, target_noise_logs: int = 850) -> None:
        """Emit realistic multi-service INFO/DEBUG/benign-WARN logs and healthy traces."""
        templates = [
            ("edge-proxy", "INFO", lambda r: f"GET /api/v1/catalog HTTP/1.1 200 {r.randint(4, 22)}ms req_id=req-{r.randint(10000,99999)}"),
            ("api-gateway", "INFO", lambda r: f"Routed POST /api/v1/orders user_id=u-{r.randint(1000,9999)} status=200 latency={r.randint(12,48)}ms"),
            ("auth-service", "INFO", lambda r: f"JWT verified sub=u-{r.randint(1000,9999)} cache_hit=true latency={r.randint(1,5)}ms"),
            ("order-service", "INFO", lambda r: f"Order created order_id=ord-{r.randint(100000,999999)} items={r.randint(1,5)} duration={r.randint(15,40)}ms"),
            ("payment-service", "INFO", lambda r: f"Charge authorized tx_id=tx-{r.randint(100000,999999)} amount_cents={r.randint(500,25000)} latency={r.randint(18,55)}ms"),
            ("inventory-service", "INFO", lambda r: f"Stock reserved sku=SKU-{r.randint(100,999)} qty={r.randint(1,3)} lock_wait={r.randint(1,6)}ms"),
            ("notification-service", "DEBUG", lambda r: f"Dispatched order confirmation email_id=em-{r.randint(10000,99999)} queue_depth={r.randint(0,4)}"),
            ("redis-cache", "DEBUG", lambda r: f"Cache GET session:u-{r.randint(1000,9999)} hit=true rtt={r.randint(1,3)}ms"),
            ("postgres-primary", "INFO", lambda r: f"checkpoint complete: wrote {r.randint(12,80)} buffers (0.4%); sync=0.002s"),
            ("api-gateway", "INFO", lambda r: f"Health probe GET /healthz 200 OK"),
            # Benign red-herring warnings across non-root-cause services
            ("notification-service", "WARN", lambda r: f"SMTP relay transient retry attempt=1 recipient_hash={r.getrandbits(24):06x}"),
            ("redis-cache", "WARN", lambda r: f"Cache miss key=catalog:sku-{r.randint(100,999)} falling back to origin"),
        ]

        total_secs = WINDOW_MINUTES * 60
        for _ in range(target_noise_logs):
            offset = self.rng.randint(0, total_secs - 1)
            ts = self.window_start + timedelta(seconds=offset)
            svc, sev, msg_fn = self.rng.choice(templates)
            self.add_log(ts, svc, sev, msg_fn(self.rng))

        # Healthy distributed traces throughout the 30-min window
        for i in range(40):
            ts = self.window_start + timedelta(seconds=i * 42 + self.rng.randint(0, 15))
            tid = self.next_trace_id()
            s1 = self.add_span(tid, None, "api-gateway", "POST /api/v1/orders", ts, self.rng.uniform(25, 65))
            s2 = self.add_span(tid, s1, "auth-service", "VerifyToken", ts + timedelta(milliseconds=2), self.rng.uniform(2, 6))
            s3 = self.add_span(tid, s1, "order-service", "CreateOrder", ts + timedelta(milliseconds=9), self.rng.uniform(18, 45))
            self.add_span(tid, s3, "inventory-service", "ReserveStock", ts + timedelta(milliseconds=12), self.rng.uniform(6, 15))
            self.add_span(tid, s3, "payment-service", "AuthorizeCharge", ts + timedelta(milliseconds=28), self.rng.uniform(10, 25))

        # Benign earlier deploy present in every scenario
        self.add_deploy(
            ts=self.window_start + timedelta(minutes=2),
            service="notification-service",
            event_type="release",
            version="v1.8.2",
            prev_version="v1.8.1",
            actor="ci-bot",
            diff_summary="Updated email template footer localization copy",
            tag="notify_benign",
        )

    def write_bundle(self, output_dir: Path, ground_truth: dict[str, Any]) -> dict[str, Any]:
        scenario_dir = (output_dir / self.scenario_id).resolve()
        if not str(scenario_dir).startswith(str(output_dir.resolve()) + "/"):
            raise ValueError(f"Unsafe output path: {scenario_dir}")
        scenario_dir.mkdir(parents=True, exist_ok=True)

        self.logs.sort(key=lambda r: r["ts"])
        self.metrics.sort(key=lambda r: (r["ts"], r["service"], r["metric_name"]))
        self.traces.sort(key=lambda r: r["start_ts"])
        self.deploys.sort(key=lambda r: r["ts"])

        incident_meta = {
            "incident_id": self.incident_id,
            "source": "synthetic",
            "scenario_name": self.scenario_id,
            "title": self.title,
            "severity": self.severity,
            "fault_started_at": iso_ts(self.fault_start),
            "window_start": iso_ts(self.window_start),
            "window_end": iso_ts(self.window_end),
            "affected_services": sorted({r["service"] for r in self.logs}),
            "raw_log_count": len(self.logs),
        }

        (scenario_dir / "incident.json").write_text(json.dumps(incident_meta, indent=2) + "\n", encoding="utf-8")
        (scenario_dir / "ground_truth.json").write_text(json.dumps(ground_truth, indent=2) + "\n", encoding="utf-8")

        with (scenario_dir / "logs.jsonl").open("w", encoding="utf-8") as f:
            for row in self.logs:
                f.write(json.dumps(row) + "\n")

        with (scenario_dir / "traces.jsonl").open("w", encoding="utf-8") as f:
            for row in self.traces:
                f.write(json.dumps(row) + "\n")

        with (scenario_dir / "deploys.jsonl").open("w", encoding="utf-8") as f:
            for row in self.deploys:
                f.write(json.dumps(row) + "\n")

        with (scenario_dir / "metrics.csv").open("w", newline="", encoding="utf-8") as f:
            writer = csv.DictWriter(
                f,
                fieldnames=["ts", "service", "metric_name", "value", "unit", "is_anomaly", "metric_window_id"],
            )
            writer.writeheader()
            writer.writerows(self.metrics)

        return {
            "scenario_id": self.scenario_id,
            "logs": len(self.logs),
            "metrics": len(self.metrics),
            "traces": len(self.traces),
            "deploys": len(self.deploys),
            "root_cause_service": ground_truth["root_cause_service"],
        }
