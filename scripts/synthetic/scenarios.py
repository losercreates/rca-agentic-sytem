"""5 scripted SRE outage scenarios with realistic noise and ground-truth labels."""

from __future__ import annotations

import random
from datetime import timedelta
from pathlib import Path
from typing import Any

from scripts.synthetic.common import ScenarioBuilder, WINDOW_MINUTES, metric_window_id


def _emit_baseline_metrics(
    b: ScenarioBuilder,
    custom_fn: Any,
) -> dict[str, list[str]]:
    """Emit 10s-resolution metrics across core services; returns anomaly window IDs by service."""
    anomaly_windows: dict[str, list[str]] = {}
    steps = (WINDOW_MINUTES * 60) // 10
    for step in range(steps):
        ts = b.window_start + timedelta(seconds=step * 10)
        in_fault = ts >= b.fault_start
        elapsed_fault_s = max(0.0, (ts - b.fault_start).total_seconds())

        series = custom_fn(step, ts, in_fault, elapsed_fault_s)
        for service, metric_name, val, unit, is_anom in series:
            mw_id = metric_window_id(b.prefix, service, metric_name, ts)
            b.metrics.append(
                {
                    "ts": ts.strftime("%Y-%m-%dT%H:%M:%SZ"),
                    "service": service,
                    "metric_name": metric_name,
                    "value": round(val, 3),
                    "unit": unit,
                    "is_anomaly": str(is_anom).lower(),
                    "metric_window_id": mw_id,
                }
            )
            if is_anom:
                anomaly_windows.setdefault(service, [])
                if mw_id not in anomaly_windows[service]:
                    anomaly_windows[service].append(mw_id)
    return anomaly_windows


def build_scenario_01(output_dir: Path, rng: random.Random) -> dict[str, Any]:
    b = ScenarioBuilder(1, "01_db_pool_exhaustion", "DB Connection Pool Exhaustion in order-service", "SEV1", rng)
    b.emit_background_noise(900)

    key_logs: list[str] = []
    key_spans: list[str] = []

    for i in range(180):
        ts = b.fault_start + timedelta(seconds=i * 5)
        tid = b.next_trace_id()
        s1 = b.add_span(tid, None, "api-gateway", "POST /api/v1/orders", ts, 5040.0, "503", True, "upstream unavailable")
        s2 = b.add_span(
            tid, s1, "order-service", "CreateOrder", ts + timedelta(milliseconds=3),
            5012.0, "ERROR", True, "HikariPool-1 - Connection is not available, request timed out after 5000ms"
        )
        l1 = b.add_log(
            ts, "order-service", "ERROR",
            f"HikariPool-1 - Connection is not available, request timed out after 5000ms (active=50/50, waiting={12 + (i % 25)})",
            trace_id=tid, span_id=s2,
        )
        b.add_log(
            ts + timedelta(milliseconds=5), "api-gateway", "ERROR",
            f"Upstream POST /orders failed status=503 trace_id={tid}",
            trace_id=tid, span_id=s1,
        )
        if len(key_logs) < 5:
            key_logs.append(l1)
            key_spans.append(s2)

    def metrics_fn(_step: int, _ts: Any, in_fault: bool, _elapsed: float) -> list[tuple[str, str, float, str, bool]]:
        return [
            ("order-service", "db_pool_active_pct", 100.0 if in_fault else rng.uniform(22, 35), "percent", in_fault),
            ("order-service", "http_5xx_rate", rng.uniform(0.65, 0.88) if in_fault else 0.001, "ratio", in_fault),
            ("postgres-primary", "cpu_usage_pct", rng.uniform(24, 31) if in_fault else rng.uniform(20, 28), "percent", False),
            ("api-gateway", "http_5xx_rate", rng.uniform(0.45, 0.70) if in_fault else 0.001, "ratio", in_fault),
        ]

    anom = _emit_baseline_metrics(b, metrics_fn)
    gt = {
        "incident_id": b.incident_id,
        "scenario_id": b.scenario_id,
        "root_cause_service": "order-service",
        "fault_type": "db_connection_pool_exhaustion",
        "root_cause_summary": "order-service leaked DB connections until HikariPool-1 reached 100% saturation (50/50 active) while postgres-primary CPU remained normal (~27%), causing 5000ms pool timeouts and cascading 503s at api-gateway.",
        "causal_chain": [
            "order-service connection pool reached 100% active connections",
            "order-service requests timed out waiting 5000ms for HikariPool-1",
            "api-gateway returned HTTP 503 on POST /api/v1/orders",
        ],
        "key_evidence": {
            "log_ids": key_logs,
            "span_ids": key_spans,
            "metric_window_ids": anom.get("order-service", [])[:4],
            "deploy_ids": [],
        },
        "expected_mitigation": [
            "Restart order-service pods to release leaked connections and enable leakDetectionThreshold",
            "Audit unclosed transaction paths in order-service CreateOrder handler",
        ],
    }
    return b.write_bundle(output_dir, gt)


def build_scenario_02(output_dir: Path, rng: random.Random) -> dict[str, Any]:
    b = ScenarioBuilder(2, "02_cascading_grpc_timeout", "Cascading gRPC Timeout from inventory-service", "SEV1", rng)
    b.emit_background_noise(920)

    key_logs: list[str] = []
    key_spans: list[str] = []

    for i in range(160):
        ts = b.fault_start + timedelta(seconds=i * 5)
        tid = b.next_trace_id()
        s_gw = b.add_span(tid, None, "api-gateway", "POST /api/v1/orders", ts, 2045.0, "504", True, "gateway timeout")
        s_ord = b.add_span(tid, s_gw, "order-service", "CreateOrder", ts + timedelta(milliseconds=2), 2010.0, "DEADLINE_EXCEEDED", True, "gRPC deadline exceeded calling inventory-service")
        s_inv = b.add_span(tid, s_ord, "inventory-service", "/inventory.v1.InventoryService/ReserveStock", ts + timedelta(milliseconds=6), 4180.0, "DEADLINE_EXCEEDED", True, "row lock wait timeout on inventory_items")

        l_inv = b.add_log(
            ts + timedelta(milliseconds=10), "inventory-service", "ERROR",
            f"ReserveStock lock contention on sku=SKU-404 wait_ms=4180 trace_id={tid}",
            trace_id=tid, span_id=s_inv,
        )
        b.add_log(
            ts + timedelta(seconds=2), "order-service", "ERROR",
            f"gRPC call /inventory.v1.InventoryService/ReserveStock failed: DEADLINE_EXCEEDED after 2000ms trace_id={tid}",
            trace_id=tid, span_id=s_ord,
        )
        if len(key_logs) < 5:
            key_logs.append(l_inv)
            key_spans.append(s_inv)

    def metrics_fn(_step: int, _ts: Any, in_fault: bool, _elapsed: float) -> list[tuple[str, str, float, str, bool]]:
        return [
            ("inventory-service", "p99_latency_ms", rng.uniform(3800, 4600) if in_fault else rng.uniform(10, 18), "ms", in_fault),
            ("order-service", "grpc_deadline_exceeded_rate", rng.uniform(0.55, 0.85) if in_fault else 0.0, "ratio", in_fault),
            ("api-gateway", "http_504_rate", rng.uniform(0.40, 0.70) if in_fault else 0.0, "ratio", in_fault),
        ]

    anom = _emit_baseline_metrics(b, metrics_fn)
    gt = {
        "incident_id": b.incident_id,
        "scenario_id": b.scenario_id,
        "root_cause_service": "inventory-service",
        "fault_type": "cascading_grpc_timeout",
        "root_cause_summary": "Lock contention in inventory-service ReserveStock pushed p99 latency above 4,000ms, breaching order-service's 2,000ms gRPC deadline and triggering cascading 504 timeouts at api-gateway.",
        "causal_chain": [
            "inventory-service ReserveStock suffered row-lock contention (~4.2s duration)",
            "order-service gRPC calls failed with DEADLINE_EXCEEDED at 2000ms",
            "api-gateway returned HTTP 504 Gateway Timeout",
        ],
        "key_evidence": {
            "log_ids": key_logs,
            "span_ids": key_spans,
            "metric_window_ids": anom.get("inventory-service", [])[:4],
            "deploy_ids": [],
        },
        "expected_mitigation": [
            "Break hot-SKU lock contention in inventory-service using optimistic concurrency / sharded counters",
            "Add circuit breaker and jittered backoff in order-service gRPC client",
        ],
    }
    return b.write_bundle(output_dir, gt)


def build_scenario_03(output_dir: Path, rng: random.Random) -> dict[str, Any]:
    b = ScenarioBuilder(3, "03_oomkill_memory_leak", "OOMKill Memory Leak in payment-service", "SEV1", rng)
    b.emit_background_noise(880)

    key_logs: list[str] = []
    key_spans: list[str] = []

    for i in range(140):
        ts = b.fault_start + timedelta(seconds=i * 6)
        tid = b.next_trace_id()
        s_gw = b.add_span(tid, None, "api-gateway", "POST /api/v1/orders", ts, 180.0, "502", True, "bad gateway")
        s_pay = b.add_span(tid, s_gw, "payment-service", "AuthorizeCharge", ts + timedelta(milliseconds=12), 140.0, "UNAVAILABLE", True, "process terminated SIGKILL (137)")

        if i % 20 == 0:
            l_oom = b.add_log(
                ts, "payment-service", "FATAL",
                f"cgroups OOM killer invoked on container payment-service: memory_rss=2048MB limit=2048MB exit_code=137",
                trace_id=tid, span_id=s_pay,
            )
            key_logs.append(l_oom)
            key_spans.append(s_pay)
        else:
            b.add_log(
                ts, "payment-service", "WARN",
                f"GC pause exceeded 950ms heap_used_pct={min(99, 84 + (i % 16))}%",
                trace_id=tid, span_id=s_pay,
            )
            b.add_log(
                ts + timedelta(milliseconds=8), "order-service", "ERROR",
                f"payment-service connection reset: EOF trace_id={tid}",
                trace_id=tid, span_id=s_gw,
            )

    def metrics_fn(step: int, _ts: Any, in_fault: bool, elapsed: float) -> list[tuple[str, str, float, str, bool]]:
        # Gradual ramp starting 5 minutes before fault_start, hitting 2048MB ceiling in fault
        ramp = min(2048.0, 480.0 + max(0, step - 60) * 18.0) if not in_fault else 2048.0 - (int(elapsed) % 120) * 2.0
        mem_anom = ramp > 1800.0
        return [
            ("payment-service", "memory_rss_mb", ramp, "MB", mem_anom),
            ("payment-service", "container_restarts", float(1 + int(elapsed // 120)) if in_fault else 0.0, "count", in_fault),
            ("api-gateway", "http_502_rate", rng.uniform(0.30, 0.55) if in_fault else 0.0, "ratio", in_fault),
        ]

    anom = _emit_baseline_metrics(b, metrics_fn)
    gt = {
        "incident_id": b.incident_id,
        "scenario_id": b.scenario_id,
        "root_cause_service": "payment-service",
        "fault_type": "oomkill_memory_leak",
        "root_cause_summary": "payment-service experienced a monotonic memory leak reaching its 2,048 MB cgroup limit, triggering repeated OOMKill (exit code 137) crash-loops and 502 Bad Gateway errors.",
        "causal_chain": [
            "payment-service memory_rss_mb climbed steadily to 2,048 MB",
            "cgroup OOM killer terminated payment-service (exit_code=137)",
            "order-service and api-gateway received EOF / HTTP 502 during crash-loops",
        ],
        "key_evidence": {
            "log_ids": key_logs[:5],
            "span_ids": key_spans[:5],
            "metric_window_ids": anom.get("payment-service", [])[:4],
            "deploy_ids": [],
        },
        "expected_mitigation": [
            "Capture heap profile and bound in-memory request/idempotency cache in payment-service",
            "Roll back recent payment-service memory allocation change or temporarily raise memory limit",
        ],
    }
    return b.write_bundle(output_dir, gt)


def build_scenario_04(output_dir: Path, rng: random.Random) -> dict[str, Any]:
    b = ScenarioBuilder(4, "04_bad_config_deploy", "Bad Config Deploy in auth-service", "SEV1", rng)
    b.emit_background_noise(900)

    culprit_deploy_id = b.add_deploy(
        ts=b.fault_start - timedelta(minutes=2),
        service="auth-service",
        event_type="config_change",
        version="v2.14.0",
        prev_version="v2.13.4",
        actor="release-pipeline",
        diff_summary="Set jwks_cache_ttl_sec=0 and jwks_upstream_url=https://idp-staging.internal/jwks",
        tag="auth_bad_cfg",
    )

    key_logs: list[str] = []
    key_spans: list[str] = []

    for i in range(180):
        ts = b.fault_start + timedelta(seconds=i * 5)
        tid = b.next_trace_id()
        s_gw = b.add_span(tid, None, "api-gateway", "POST /api/v1/orders", ts, 310.0, "401", True, "auth failed")
        s_auth = b.add_span(tid, s_gw, "auth-service", "VerifyToken", ts + timedelta(milliseconds=2), 302.0, "UNAUTHENTICATED", True, "JWKS_FETCH_TIMEOUT: https://idp-staging.internal/jwks")
        l_auth = b.add_log(
            ts, "auth-service", "ERROR",
            f"JWKS_FETCH_TIMEOUT url=https://idp-staging.internal/jwks cache_ttl=0s trace_id={tid}",
            trace_id=tid, span_id=s_auth,
        )
        b.add_log(
            ts + timedelta(milliseconds=4), "api-gateway", "ERROR",
            f"Auth rejected request status=401 trace_id={tid}",
            trace_id=tid, span_id=s_gw,
        )
        if len(key_logs) < 5:
            key_logs.append(l_auth)
            key_spans.append(s_auth)

    def metrics_fn(_step: int, _ts: Any, in_fault: bool, _elapsed: float) -> list[tuple[str, str, float, str, bool]]:
        return [
            ("auth-service", "auth_error_rate", rng.uniform(0.85, 0.99) if in_fault else 0.002, "ratio", in_fault),
            ("api-gateway", "http_401_rate", rng.uniform(0.75, 0.95) if in_fault else 0.005, "ratio", in_fault),
        ]

    anom = _emit_baseline_metrics(b, metrics_fn)
    gt = {
        "incident_id": b.incident_id,
        "scenario_id": b.scenario_id,
        "root_cause_service": "auth-service",
        "fault_type": "bad_config_deploy",
        "root_cause_summary": "auth-service config_change v2.14.0 deployed 2 minutes before the outage set jwks_cache_ttl_sec=0 and pointed jwks_upstream_url to idp-staging.internal, causing JWKS_FETCH_TIMEOUT and a 401 storm.",
        "causal_chain": [
            f"Deploy {culprit_deploy_id} updated auth-service config to v2.14.0",
            "auth-service failed JWKS fetches against idp-staging.internal with cache disabled",
            "api-gateway rejected incoming traffic with HTTP 401",
        ],
        "key_evidence": {
            "log_ids": key_logs,
            "span_ids": key_spans,
            "metric_window_ids": anom.get("auth-service", [])[:4],
            "deploy_ids": [culprit_deploy_id],
        },
        "expected_mitigation": [
            f"Roll back auth-service from v2.14.0 to v2.13.4 ({culprit_deploy_id})",
            "Add config schema validation rejecting staging URLs and zero JWKS TTL in production",
        ],
    }
    return b.write_bundle(output_dir, gt)


def build_scenario_05(output_dir: Path, rng: random.Random) -> dict[str, Any]:
    b = ScenarioBuilder(5, "05_telecom_packet_loss", "Telecom-Style Packet Loss Degradation in edge-proxy", "SEV1", rng)
    b.emit_background_noise(900)

    key_logs: list[str] = []
    key_spans: list[str] = []

    for i in range(160):
        ts = b.fault_start + timedelta(seconds=i * 5)
        tid = b.next_trace_id()
        s_edge = b.add_span(tid, None, "edge-proxy", "IngressForward", ts, 1650.0, "ECONNRESET", True, "partial frame read / TCP retransmit timeout")
        s_gw = b.add_span(tid, s_edge, "api-gateway", "POST /api/v1/orders", ts + timedelta(milliseconds=120), 42.0, "OK", False, None)
        l_edge = b.add_log(
            ts, "edge-proxy", "ERROR",
            f"Transport ECONNRESET on upstream link eth0: tcp_retransmits={rng.randint(14, 42)} packet_loss_pct=24.3 trace_id={tid}",
            trace_id=tid, span_id=s_edge,
        )
        b.add_log(
            ts + timedelta(milliseconds=15), "edge-proxy", "WARN",
            f"gRPC partial frame truncated from peer=api-gateway rtt_jitter_ms={rng.randint(95, 240)}",
            trace_id=tid, span_id=s_edge,
        )
        if len(key_logs) < 5:
            key_logs.append(l_edge)
            key_spans.append(s_edge)

    def metrics_fn(_step: int, _ts: Any, in_fault: bool, _elapsed: float) -> list[tuple[str, str, float, str, bool]]:
        return [
            ("edge-proxy", "packet_loss_pct", rng.uniform(18.5, 29.0) if in_fault else rng.uniform(0.0, 0.05), "percent", in_fault),
            ("edge-proxy", "tcp_retransmit_rate", rng.uniform(0.15, 0.32) if in_fault else 0.001, "ratio", in_fault),
            ("edge-proxy", "cpu_usage_pct", rng.uniform(18, 26), "percent", False),
            ("api-gateway", "cpu_usage_pct", rng.uniform(15, 24), "percent", False),
        ]

    anom = _emit_baseline_metrics(b, metrics_fn)
    gt = {
        "incident_id": b.incident_id,
        "scenario_id": b.scenario_id,
        "root_cause_service": "edge-proxy",
        "fault_type": "telecom_packet_loss_degradation",
        "root_cause_summary": "edge-proxy suffered 18-29% packet loss and elevated TCP retransmissions on eth0 while backend CPU/latency remained healthy, causing asymmetric ECONNRESET and truncated gRPC frames.",
        "causal_chain": [
            "edge-proxy interface packet_loss_pct spiked to ~24% with high TCP retransmissions",
            "edge-proxy dropped/truncated frames producing ECONNRESET errors",
            "Downstream api-gateway spans completed normally once requests arrived",
        ],
        "key_evidence": {
            "log_ids": key_logs,
            "span_ids": key_spans,
            "metric_window_ids": anom.get("edge-proxy", [])[:4],
            "deploy_ids": [],
        },
        "expected_mitigation": [
            "Drain traffic from degraded edge-proxy node / switch interface eth0",
            "Enable active link-quality probing and automated BGP/ingress failover on packet_loss_pct > 2%",
        ],
    }
    return b.write_bundle(output_dir, gt)


SCENARIO_BUILDERS = (
    build_scenario_01,
    build_scenario_02,
    build_scenario_03,
    build_scenario_04,
    build_scenario_05,
)
