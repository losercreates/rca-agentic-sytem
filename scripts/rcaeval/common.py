"""Shared safety, parsing, and normalization helpers for RCAEval RE3-OB conversion."""

from __future__ import annotations

import hashlib
import math
import random
import re
import zipfile
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

ONLINE_BOUTIQUE_SERVICES: tuple[str, ...] = (
    "productcatalogservice",
    "recommendationservice",
    "checkoutservice",
    "currencyservice",
    "paymentservice",
    "shippingservice",
    "emailservice",
    "cartservice",
    "adservice",
    "redis-cart",
    "frontend",
    "loadgenerator",
)

FAULT_DESCRIPTIONS: dict[str, str] = {
    "f1": "Code-level fault F1 (abnormal exception / error handling bug)",
    "f2": "Code-level fault F2 (return/logic defect affecting gRPC responses)",
    "f3": "Code-level fault F3 (incorrect payload/parameter or resource bug)",
    "f4": "Code-level fault F4 (runtime exception / serialization or dependency bug)",
    "f5": "Code-level fault F5 (Online Boutique-specific code-level defect)",
}

ALLOWED_SEVERITIES = frozenset({"TRACE", "DEBUG", "INFO", "WARN", "ERROR", "FATAL"})
_SAFE_ID_RE = re.compile(r"[^a-zA-Z0-9_-]+")
_STACK_ERR_RE = re.compile(
    r"(traceback|exception|panic:|fatal|error|err=|failed|deadline_exceeded|"
    r"unavailable|internal server error|status[=:\s]+5\d\d|grpc.*code[=:\s]+(2|4|13|14)|"
    r"nullpointer|nil pointer|segfault|oomkill|exit code 137)",
    re.IGNORECASE,
)
_WARN_RE = re.compile(r"(warn|warning|retry|timeout|slow|degraded|backoff)", re.IGNORECASE)
_FATAL_RE = re.compile(r"(fatal|panic:|oomkill|crashloop|exit code 137)", re.IGNORECASE)


@dataclass(frozen=True)
class CaseIdentity:
    case_key: str
    incident_id: str
    service: str
    fault_code: str
    instance_id: str
    case_hash: str


def sanitize_id(raw: str) -> str:
    cleaned = _SAFE_ID_RE.sub("_", raw.strip()).strip("_")
    return cleaned or "unknown"


def short_hash(text: str, length: int = 6) -> str:
    return hashlib.sha256(text.encode("utf-8")).hexdigest()[:length]


def ensure_within_base(base_dir: Path, target: Path) -> Path:
    base_res = base_dir.resolve()
    target_res = target.resolve()
    if not target_res.is_relative_to(base_res):
        raise ValueError(f"Path escapes base directory: {target_res} not inside {base_res}")
    return target_res


def safe_extract_zip(zip_path: Path, dest_dir: Path) -> None:
    """Extract a zip archive while rejecting Zip-Slip traversal entries."""
    dest_res = dest_dir.resolve()
    dest_res.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(zip_path, "r") as zf:
        for member in zf.infolist():
            member_path = (dest_res / member.filename).resolve()
            if not member_path.is_relative_to(dest_res):
                raise ValueError(f"Zip-Slip traversal rejected in archive member: {member.filename}")
        zf.extractall(dest_res)


def parse_case_identity(case_dir: Path) -> CaseIdentity | None:
    """Parse RCAEval RE3-OB case identity from folder naming conventions.

    Supported layouts:
      - re3ob_<service>_<fault>_<instance>
      - <service>_<fault>/<instance>
    """
    name = case_dir.name
    parent_name = case_dir.parent.name

    m_flat = re.match(r"^(?:re3[-_]?ob_)?([a-z0-9-]+)_(f[1-5]|[a-z0-9-]+)_(\d+)$", name, re.IGNORECASE)
    if m_flat:
        svc, fault, inst = m_flat.group(1).lower(), m_flat.group(2).lower(), m_flat.group(3)
        case_key = sanitize_id(f"re3ob_{svc}_{fault}_{inst}")
        return CaseIdentity(
            case_key=case_key,
            incident_id=f"inc_{case_key}",
            service=svc,
            fault_code=fault,
            instance_id=inst,
            case_hash=short_hash(case_key, 6),
        )

    m_nested = re.match(r"^([a-z0-9-]+)_(f[1-5]|[a-z0-9-]+)$", parent_name, re.IGNORECASE)
    if m_nested and re.match(r"^\d+$", name):
        svc, fault, inst = m_nested.group(1).lower(), m_nested.group(2).lower(), name
        case_key = sanitize_id(f"re3ob_{svc}_{fault}_{inst}")
        return CaseIdentity(
            case_key=case_key,
            incident_id=f"inc_{case_key}",
            service=svc,
            fault_code=fault,
            instance_id=inst,
            case_hash=short_hash(case_key, 6),
        )

    return None


def iso_ts(dt: datetime) -> str:
    return dt.astimezone(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def parse_timestamp(raw: Any) -> datetime | None:
    """Parse Unix s/ms/us/ns numbers or ISO-8601 strings into UTC datetime."""
    if raw is None:
        return None
    if isinstance(raw, datetime):
        return raw.replace(tzinfo=timezone.utc) if raw.tzinfo is None else raw.astimezone(timezone.utc)
    text = str(raw).strip()
    if not text or text.lower() in {"nan", "none", "null", "nat"}:
        return None

    # Numeric epoch?
    try:
        val = float(text)
        if not math.isfinite(val) or val <= 0:
            return None
        if val > 1e17:  # nanoseconds
            val /= 1e9
        elif val > 1e14:  # microseconds
            val /= 1e6
        elif val > 1e11:  # milliseconds
            val /= 1e3
        return datetime.fromtimestamp(val, tz=timezone.utc)
    except ValueError:
        pass

    # ISO-8601 fallback
    iso = text.replace("Z", "+00:00")
    try:
        dt = datetime.fromisoformat(iso)
        return dt.replace(tzinfo=timezone.utc) if dt.tzinfo is None else dt.astimezone(timezone.utc)
    except ValueError:
        return None


def normalize_severity(raw_level: Any, message: str) -> str:
    if raw_level is not None:
        lvl = str(raw_level).strip().upper()
        if lvl == "WARNING":
            lvl = "WARN"
        elif lvl in {"ERR", "SEVERE", "CRITICAL"}:
            lvl = "ERROR"
        if lvl in ALLOWED_SEVERITIES:
            return lvl
    if _FATAL_RE.search(message):
        return "FATAL"
    if _STACK_ERR_RE.search(message):
        return "ERROR"
    if _WARN_RE.search(message):
        return "WARN"
    return "INFO"


def split_metric_column(col_name: str) -> tuple[str, str]:
    """Split '{service}_{metric_name}' into (service, metric_name)."""
    low = col_name.strip()
    for svc in ONLINE_BOUTIQUE_SERVICES:
        prefix = svc + "_"
        if low.lower().startswith(prefix):
            return svc, low[len(prefix):]
        prefix_dash = svc + "-"
        if low.lower().startswith(prefix_dash):
            return svc, low[len(prefix_dash):]
    if "_" in low:
        head, tail = low.split("_", 1)
        return head.lower(), tail
    return "unknown", low


def infer_metric_unit(metric_name: str) -> str:
    low = metric_name.lower()
    if "cpu" in low:
        return "percent"
    if "mem" in low:
        return "bytes"
    if "latency" in low or "duration" in low:
        return "ms"
    if "error" in low:
        return "ratio"
    if "workload" in low or "qps" in low or "rps" in low:
        return "req_per_s"
    return ""


def normalize_parent_span_id(val: Any) -> str | None:
    if val is None:
        return None
    s = str(val).strip()
    if not s or s.lower() in {"none", "null", "nan", "0", ""}:
        return None
    return s


def finite_float(val: Any) -> float | None:
    try:
        f = float(val)
    except (TypeError, ValueError):
        return None
    return f if math.isfinite(f) else None


def label_free_sample_logs(
    logs: list[dict[str, Any]],
    max_logs: int,
    rng: random.Random,
) -> list[dict[str, Any]]:
    """Deterministically retain all FATAL/ERROR logs first, then WARN, then INFO/DEBUG.

    Strictly label-free: never reads ground_truth or root_cause_service.
    """
    if len(logs) <= max_logs:
        return logs

    severe = [r for r in logs if r["severity"] in {"FATAL", "ERROR"}]
    warns = [r for r in logs if r["severity"] == "WARN"]
    normal = [r for r in logs if r["severity"] not in {"FATAL", "ERROR", "WARN"}]

    if len(severe) >= max_logs:
        rng.shuffle(severe)
        chosen = severe[:max_logs]
    else:
        chosen = list(severe)
        remaining = max_logs - len(chosen)
        if len(warns) >= remaining:
            rng.shuffle(warns)
            chosen.extend(warns[:remaining])
        else:
            chosen.extend(warns)
            remaining = max_logs - len(chosen)
            if len(normal) > remaining:
                step = len(normal) / remaining
                chosen.extend(normal[int(i * step)] for i in range(remaining))
            else:
                chosen.extend(normal)

    chosen.sort(key=lambda r: r["ts"])
    return chosen


def label_free_sample_spans(
    spans: list[dict[str, Any]],
    max_spans: int,
    rng: random.Random,
) -> list[dict[str, Any]]:
    """Retain error traces first, then slowest/sampled normal traces (label-free)."""
    if len(spans) <= max_spans:
        return spans

    errors = [s for s in spans if s["is_error"]]
    normals = [s for s in spans if not s["is_error"]]

    if len(errors) >= max_spans:
        rng.shuffle(errors)
        chosen = errors[:max_spans]
    else:
        chosen = list(errors)
        remaining = max_spans - len(chosen)
        if len(normals) > remaining:
            normals.sort(key=lambda s: s["duration_ms"], reverse=True)
            top_slow = remaining // 3
            chosen.extend(normals[:top_slow])
            rest = normals[top_slow:]
            need = remaining - top_slow
            step = len(rest) / max(1, need)
            chosen.extend(rest[int(i * step)] for i in range(min(need, len(rest))))
        else:
            chosen.extend(normals)

    chosen.sort(key=lambda s: s["start_ts"])
    return chosen
