export interface IncidentSummary {
  has_report: boolean;
  predicted_service?: string;
  ground_truth_service?: string;
  fault_type?: string;
  top1_hit?: boolean;
  verified?: boolean;
  citation_precision?: number;
  retry_count?: number;
  total_tool_calls?: number;
  total_cost_usd?: number;
  total_latency_ms?: number;
}

export interface Incident {
  incident_id: string;
  source: 'synthetic' | 'rcaeval_re3_ob';
  scenario_name: string;
  title: string;
  status: string;
  severity: string;
  fault_started_at: string;
  window_start: string;
  window_end: string;
  affected_services: string[];
  raw_log_count: number;
  dedup_cluster_count: number;
  compression_ratio: number;
  ground_truth?: {
    root_cause_service?: string;
    fault_type?: string;
    fault_code?: string;
    root_cause_summary?: string;
  };
  summary: IncidentSummary;
}

export interface LogCluster {
  cluster_id: string;
  service: string;
  severity: string;
  occurrence_count: number;
  first_seen: string;
  last_seen: string;
  anomaly_score: number;
  template: string;
  sample_log_id: string;
}

export interface MetricWindow {
  metric_window_id: string;
  service: string;
  metric_name: string;
  unit: string;
  window_start: string;
  window_end: string;
  min: number;
  max: number;
  avg: number;
  p95: number;
  sample_count: number;
  any_anomaly: boolean;
  points?: Array<{ ts: string; value: number; is_anomaly: boolean }>;
}

export interface ToolCall {
  step_index: number;
  step_type: 'tool_call' | 'rca_synthesis' | 'citation_retry';
  tool_name: string;
  tool_args: Record<string, unknown>;
  returned_evidence_ids: string[];
  prompt_tokens: number;
  completion_tokens: number;
  estimated_cost_usd: number;
  latency_ms: number;
  status: string;
  error_message: string;
}

export interface RcaTimelineEntry {
  ts: string;
  service: string;
  event: string;
  evidence_ids: string[];
}

export interface RcaClaim {
  claim: string;
  evidence_ids: string[];
}

export interface RcaReport {
  report_id: string;
  incident_id: string;
  root_cause_service: string;
  root_cause_summary: string;
  confidence_score: number;
  timeline: RcaTimelineEntry[];
  claims: RcaClaim[];
  recommended_mitigation: {
    immediate_actions?: string[];
    long_term_fixes?: string[];
  } | string[];
  verified: boolean;
  hallucinated_ids: string[];
  citation_precision: number;
  retry_count: number;
  total_tool_calls: number;
  total_prompt_tokens: number;
  total_completion_tokens: number;
  total_cost_usd: number;
  total_latency_ms: number;
}

export interface IncidentDetail {
  incident: Incident;
  clusters: LogCluster[];
  anomaly_metrics: MetricWindow[];
  tool_calls: ToolCall[];
  report: RcaReport | null;
}

export interface EvidenceRecord {
  type: 'log' | 'span' | 'metric_window' | 'deploy';
  evidence_id: string;
  data: Record<string, unknown>;
}

export interface TraceSpan {
  span_id: string;
  trace_id: string;
  parent_span_id: string;
  service: string;
  operation_name: string;
  start_ts: string;
  duration_ms: number;
  status_code: string;
  is_error: boolean;
  error_message: string;
}

export interface BenchmarkSuite {
  count: number;
  top1_hits: number;
  top1_accuracy: number;
  verified_count: number;
  verified_rate: number;
  mean_citation_precision: number;
  zero_hallucination_rate: number;
  retry_rate: number;
  avg_compression_ratio: number;
  avg_raw_logs: number;
  avg_clusters: number;
  latency_p50_ms: number;
  latency_p95_ms: number;
  avg_tool_calls: number;
  max_tool_calls: number;
  avg_total_tokens: number;
  avg_cost_usd: number;
  total_cost_usd: number;
  by_fault_type: Record<
    string,
    {
      count: number;
      top1_hits: number;
      top1_accuracy: number;
      verified_rate: number;
      mean_citation_precision: number;
      avg_cost_usd: number;
    }
  >;
}

export interface BenchmarkPayload {
  metadata: { mode: string; suites: string[] };
  suites: Record<string, BenchmarkSuite>;
}
