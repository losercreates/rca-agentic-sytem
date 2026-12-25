# PROJECT_SPEC.md — Cognitive SRE Incident Auto-Triage & RCA Engine

## 1. System Overview

A local-first, production-styled **AI-powered SRE Incident Triage & Root Cause Analysis (RCA) Engine** built in **C++20**, **PostgreSQL 16**, and **Redis 7**.

**Core Pipeline:**
1. Ingest noisy distributed-system telemetry (logs, metric time-series, trace spans, deploy events) via Redis Streams.
2. Deterministically compress and deduplicate anomalies in C++ (Drain-style template extraction + time-window grouping) before invoking any LLM.
3. Run a bounded C++ tool-calling state machine (max 6 tool calls, token & USD budget guards) backed by 4 read-only PostgreSQL tools.
4. Validate structured JSON output and verify every cited `evidence_id` deterministically in C++ against tool-returned IDs (`<= 1` self-correction retry).

---

## 2. 5-Phase Roadmap

| Phase | Scope | Status |
|---|---|---|
| **Phase 1** | Repo init, `AGENTS.md`, `PROJECT_SPEC.md`, `docker-compose.yml` (Postgres 16 + Redis 7), `001_init.sql` 8-table schema, C++20/CMake skeleton + GoogleTest DB/Redis smoke test, 5-scenario Python synthetic outage generator | **Complete** |
| **Phase 2** | C++ Redis Streams ingestion worker, Drain-style log template deduplicator/clusterer, telemetry query layer, compression ratio & query latency tests | **Complete** |
| **Phase 3** | OpenAI-compatible C++ LLM Gateway (OpenRouter / Gemini Tier 1), 4 read-only tool handlers, max-6-step state machine, JSON schema validator, deterministic C++ citation verifier | **Complete** |
| **Phase 4** | RCAEval `RE3-OB` ingestion adapter (30 real Google Online Boutique gRPC failures) + automated benchmark harness generating Markdown accuracy/citation/latency/cost report | **Complete** |
| **Phase 5** | Lightweight React + Vite Incident Replay UI, architecture diagrams, demo replay script | **Complete** |

---

## 3. PostgreSQL 16 Schema Contract (`migrations/001_init.sql`)

Designed to unify **synthetic scenarios** and **RCAEval `RE3-OB`** without schema changes:

1. `incidents`: Incident lifecycle (`ingesting` -> `ready` -> `investigating` -> `completed` | `failed`), `source` (`synthetic` | `rcaeval_re3_ob`), `fault_started_at`, `window_start`/`window_end`, `raw_log_count`, `dedup_cluster_count`, `ground_truth JSONB`.
2. `logs`: Raw log records with `log_id TEXT PRIMARY KEY`, `(incident_id, service, severity, ts DESC)` composite index, `pg_trgm` GIN index on `message`, `trace_id`, `template_id`, `cluster_id`.
3. `log_clusters`: Deduplicated Drain-style templates (`template`, `template_hash`, `occurrence_count`, `anomaly_score`, `sample_log_id`, `tokens_sample JSONB`).
4. `metrics`: High-res time-series datapoints grouped into deterministic `metric_window_id` buckets (`(incident_id, service, metric_name, ts)` + `(incident_id, metric_window_id)`).
5. `trace_spans`: Distributed spans with `span_id TEXT PRIMARY KEY`, `trace_id`, `parent_span_id`, `service`, `operation_name`, `duration_ms`, `status_code`, `is_error`, `tags JSONB`.
6. `deploys`: Release/config/rollback events with `deploy_id TEXT PRIMARY KEY`, `service`, `event_type`, `version`, `prev_version`, `diff_summary`.
7. `tool_calls`: Full audit trail of every LLM step & tool invocation (`step_index`, `tool_name`, `tool_args JSONB`, `returned_evidence_ids TEXT[]`, `prompt_tokens`, `completion_tokens`, `estimated_cost_usd`, `latency_ms`).
8. `rca_reports`: Final structured RCA (`root_cause_service`, `root_cause_summary`, `confidence_score`, `timeline JSONB`, `claims JSONB`, `recommended_mitigation JSONB`), plus deterministic verification metrics (`verified`, `hallucinated_ids`, `citation_precision`, `retry_count`).

---

## 4. Read-Only Agent Tools & Evidence IDs

| Tool Name | Parameters | Returned Evidence ID |
|---|---|---|
| `search_logs` | `service, severity, query, start_ts, end_ts, limit` | `log_id` (`log_...`) |
| `query_metrics` | `service, metric_name, start_ts, end_ts` | `metric_window_id` (`mw_...`) |
| `get_trace` / `list_error_traces` | `trace_id` / `service, start_ts, end_ts` | `span_id` (`span_...`) |
| `get_recent_deploys` | `service, window_minutes` | `deploy_id` (`dep_...`) |

---

## 5. Structured RCA Output Schema

```json
{
  "root_cause_service": "order-service",
  "root_cause_summary": "Concise technical explanation of the failure mechanism.",
  "confidence_score": 0.92,
  "timeline": [
    {
      "ts": "2026-01-15T10:12:00Z",
      "service": "order-service",
      "event": "DB connection pool saturation reached 100%",
      "evidence_ids": ["mw_01_order_db_pool_012", "log_01_00412"]
    }
  ],
  "claims": [
    {
      "claim": "order-service exhausted its connection pool while postgres-primary CPU remained normal.",
      "evidence_ids": ["log_01_00412", "mw_01_order_db_pool_012", "mw_01_pg_cpu_012"]
    }
  ],
  "recommended_mitigation": {
    "immediate_actions": ["Restart leaking order-service pods / drain idle transactions"],
    "long_term_fixes": ["Enforce transaction context timeouts and connection leak detection"]
  }
}
```

---

## 6. Synthetic & Real-World Evaluation Targets

- **Phase 1 Synthetic Suite (5 Scenarios):**
  1. `01_db_pool_exhaustion` (`order-service`)
  2. `02_cascading_grpc_timeout` (`inventory-service`)
  3. `03_oomkill_memory_leak` (`payment-service`)
  4. `04_bad_config_deploy` (`auth-service`)
  5. `05_telecom_packet_loss` (`edge-proxy`)
- **Phase 4 Benchmark (`RCAEval RE3-OB`):** 30 real code-level gRPC microservice failures from Google Online Boutique.
- **Reported Metrics:** Top-1 Root-Cause Service Accuracy, Verified Citation Precision, p50/p95 End-to-End Latency, Average Tokens & USD Cost per Incident.
