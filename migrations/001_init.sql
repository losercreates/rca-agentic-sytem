-- 001_init.sql: Core PostgreSQL 16 schema for Cognitive SRE RCA Engine
-- Designed to support both Phase 1 synthetic incidents and Phase 4 RCAEval RE3-OB.

CREATE EXTENSION IF NOT EXISTS pg_trgm;

CREATE TABLE IF NOT EXISTS schema_migrations (
    version TEXT PRIMARY KEY,
    applied_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

-- 1. Incidents
CREATE TABLE IF NOT EXISTS incidents (
    incident_id TEXT PRIMARY KEY,
    source TEXT NOT NULL CHECK (source IN ('synthetic', 'rcaeval_re3_ob')),
    scenario_name TEXT NOT NULL,
    title TEXT NOT NULL,
    status TEXT NOT NULL DEFAULT 'ingesting'
        CHECK (status IN ('ingesting', 'ready', 'investigating', 'completed', 'failed')),
    severity TEXT NOT NULL DEFAULT 'SEV1'
        CHECK (severity IN ('SEV1', 'SEV2', 'SEV3', 'SEV4')),
    fault_started_at TIMESTAMPTZ NOT NULL,
    window_start TIMESTAMPTZ NOT NULL,
    window_end TIMESTAMPTZ NOT NULL,
    affected_services TEXT[] NOT NULL DEFAULT '{}',
    raw_log_count INTEGER NOT NULL DEFAULT 0,
    dedup_cluster_count INTEGER NOT NULL DEFAULT 0,
    ground_truth JSONB,
    metadata JSONB NOT NULL DEFAULT '{}'::jsonb,
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE INDEX IF NOT EXISTS idx_incidents_source_status
    ON incidents (source, status);
CREATE INDEX IF NOT EXISTS idx_incidents_fault_started
    ON incidents (fault_started_at DESC);

-- 2. Raw Logs
CREATE TABLE IF NOT EXISTS logs (
    log_id TEXT PRIMARY KEY,
    incident_id TEXT NOT NULL REFERENCES incidents(incident_id) ON DELETE CASCADE,
    ts TIMESTAMPTZ NOT NULL,
    service TEXT NOT NULL,
    severity TEXT NOT NULL
        CHECK (severity IN ('TRACE', 'DEBUG', 'INFO', 'WARN', 'ERROR', 'FATAL')),
    trace_id TEXT,
    span_id TEXT,
    host TEXT,
    message TEXT NOT NULL,
    template_id TEXT,
    cluster_id TEXT,
    attributes JSONB NOT NULL DEFAULT '{}'::jsonb
);

CREATE INDEX IF NOT EXISTS idx_logs_incident_svc_sev_ts
    ON logs (incident_id, service, severity, ts DESC);
CREATE INDEX IF NOT EXISTS idx_logs_incident_ts
    ON logs (incident_id, ts);
CREATE INDEX IF NOT EXISTS idx_logs_cluster
    ON logs (incident_id, cluster_id)
    WHERE cluster_id IS NOT NULL;
CREATE INDEX IF NOT EXISTS idx_logs_trace
    ON logs (incident_id, trace_id)
    WHERE trace_id IS NOT NULL;
CREATE INDEX IF NOT EXISTS idx_logs_message_trgm
    ON logs USING GIN (message gin_trgm_ops);

-- 3. Deduplicated Log Clusters (Drain-style templates)
CREATE TABLE IF NOT EXISTS log_clusters (
    cluster_id TEXT PRIMARY KEY,
    incident_id TEXT NOT NULL REFERENCES incidents(incident_id) ON DELETE CASCADE,
    service TEXT NOT NULL,
    severity TEXT NOT NULL
        CHECK (severity IN ('TRACE', 'DEBUG', 'INFO', 'WARN', 'ERROR', 'FATAL')),
    template TEXT NOT NULL,
    template_hash TEXT NOT NULL,
    occurrence_count INTEGER NOT NULL CHECK (occurrence_count > 0),
    first_seen TIMESTAMPTZ NOT NULL,
    last_seen TIMESTAMPTZ NOT NULL,
    sample_log_id TEXT,
    sample_message TEXT NOT NULL,
    anomaly_score DOUBLE PRECISION NOT NULL DEFAULT 0.0,
    tokens_sample JSONB NOT NULL DEFAULT '[]'::jsonb,
    CONSTRAINT uq_log_clusters_template UNIQUE (incident_id, service, severity, template_hash)
);

CREATE INDEX IF NOT EXISTS idx_log_clusters_incident_score
    ON log_clusters (incident_id, anomaly_score DESC, occurrence_count DESC);

-- 4. Metrics Time-Series (grouped into deterministic metric_window_id buckets)
CREATE TABLE IF NOT EXISTS metrics (
    id BIGSERIAL PRIMARY KEY,
    metric_window_id TEXT NOT NULL,
    incident_id TEXT NOT NULL REFERENCES incidents(incident_id) ON DELETE CASCADE,
    ts TIMESTAMPTZ NOT NULL,
    service TEXT NOT NULL,
    metric_name TEXT NOT NULL,
    value DOUBLE PRECISION NOT NULL,
    unit TEXT NOT NULL DEFAULT '',
    is_anomaly BOOLEAN NOT NULL DEFAULT FALSE,
    labels JSONB NOT NULL DEFAULT '{}'::jsonb
);

CREATE INDEX IF NOT EXISTS idx_metrics_incident_svc_name_ts
    ON metrics (incident_id, service, metric_name, ts);
CREATE INDEX IF NOT EXISTS idx_metrics_window
    ON metrics (incident_id, metric_window_id);

-- 5. Distributed Trace Spans
CREATE TABLE IF NOT EXISTS trace_spans (
    span_id TEXT PRIMARY KEY,
    incident_id TEXT NOT NULL REFERENCES incidents(incident_id) ON DELETE CASCADE,
    trace_id TEXT NOT NULL,
    parent_span_id TEXT,
    service TEXT NOT NULL,
    operation_name TEXT NOT NULL,
    start_ts TIMESTAMPTZ NOT NULL,
    duration_ms DOUBLE PRECISION NOT NULL CHECK (duration_ms >= 0),
    status_code TEXT NOT NULL DEFAULT 'OK',
    is_error BOOLEAN NOT NULL DEFAULT FALSE,
    error_message TEXT,
    tags JSONB NOT NULL DEFAULT '{}'::jsonb
);

CREATE INDEX IF NOT EXISTS idx_spans_incident_trace
    ON trace_spans (incident_id, trace_id, start_ts);
CREATE INDEX IF NOT EXISTS idx_spans_incident_svc_err_ts
    ON trace_spans (incident_id, service, is_error, start_ts DESC);
CREATE INDEX IF NOT EXISTS idx_spans_incident_ts
    ON trace_spans (incident_id, start_ts);

-- 6. Deploys & Config Changes
CREATE TABLE IF NOT EXISTS deploys (
    deploy_id TEXT PRIMARY KEY,
    incident_id TEXT NOT NULL REFERENCES incidents(incident_id) ON DELETE CASCADE,
    ts TIMESTAMPTZ NOT NULL,
    service TEXT NOT NULL,
    event_type TEXT NOT NULL DEFAULT 'release'
        CHECK (event_type IN ('release', 'config_change', 'rollback', 'feature_flag', 'scaling')),
    version TEXT NOT NULL,
    prev_version TEXT,
    actor TEXT,
    commit_sha TEXT,
    diff_summary TEXT NOT NULL DEFAULT '',
    metadata JSONB NOT NULL DEFAULT '{}'::jsonb
);

CREATE INDEX IF NOT EXISTS idx_deploys_incident_svc_ts
    ON deploys (incident_id, service, ts DESC);

-- 7. Bounded Investigation Tool Calls & LLM Step Audit
CREATE TABLE IF NOT EXISTS tool_calls (
    id BIGSERIAL PRIMARY KEY,
    incident_id TEXT NOT NULL REFERENCES incidents(incident_id) ON DELETE CASCADE,
    step_index INTEGER NOT NULL CHECK (step_index >= 0),
    step_type TEXT NOT NULL DEFAULT 'tool_call'
        CHECK (step_type IN ('tool_call', 'rca_synthesis', 'citation_retry')),
    tool_name TEXT NOT NULL,
    tool_args JSONB NOT NULL DEFAULT '{}'::jsonb,
    tool_result_summary JSONB NOT NULL DEFAULT '{}'::jsonb,
    returned_evidence_ids TEXT[] NOT NULL DEFAULT '{}',
    llm_provider TEXT,
    llm_model TEXT,
    prompt_tokens INTEGER NOT NULL DEFAULT 0,
    completion_tokens INTEGER NOT NULL DEFAULT 0,
    estimated_cost_usd NUMERIC(10, 6) NOT NULL DEFAULT 0,
    latency_ms INTEGER NOT NULL DEFAULT 0,
    status TEXT NOT NULL DEFAULT 'ok'
        CHECK (status IN ('ok', 'error', 'rate_limited', 'budget_exceeded')),
    error_message TEXT,
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE INDEX IF NOT EXISTS idx_tool_calls_incident_step
    ON tool_calls (incident_id, step_index, id);

-- 8. Citation-Verified RCA Reports
CREATE TABLE IF NOT EXISTS rca_reports (
    report_id TEXT PRIMARY KEY,
    incident_id TEXT NOT NULL REFERENCES incidents(incident_id) ON DELETE CASCADE,
    root_cause_service TEXT NOT NULL,
    root_cause_summary TEXT NOT NULL,
    confidence_score DOUBLE PRECISION NOT NULL
        CHECK (confidence_score >= 0.0 AND confidence_score <= 1.0),
    timeline JSONB NOT NULL,
    claims JSONB NOT NULL,
    recommended_mitigation JSONB NOT NULL,
    raw_llm_response JSONB NOT NULL,
    verified BOOLEAN NOT NULL DEFAULT FALSE,
    verification_errors JSONB NOT NULL DEFAULT '[]'::jsonb,
    hallucinated_ids TEXT[] NOT NULL DEFAULT '{}',
    citation_precision DOUBLE PRECISION NOT NULL DEFAULT 0.0,
    retry_count INTEGER NOT NULL DEFAULT 0,
    total_tool_calls INTEGER NOT NULL DEFAULT 0,
    total_prompt_tokens INTEGER NOT NULL DEFAULT 0,
    total_completion_tokens INTEGER NOT NULL DEFAULT 0,
    total_cost_usd NUMERIC(10, 6) NOT NULL DEFAULT 0,
    total_latency_ms INTEGER NOT NULL DEFAULT 0,
    llm_provider TEXT,
    llm_model TEXT,
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE INDEX IF NOT EXISTS idx_rca_reports_incident
    ON rca_reports (incident_id, created_at DESC);

INSERT INTO schema_migrations (version)
VALUES ('001_init')
ON CONFLICT (version) DO NOTHING;
