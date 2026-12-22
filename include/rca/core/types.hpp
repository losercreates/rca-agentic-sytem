#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace rca::core {

struct Incident {
    std::string incident_id;
    std::string source;         // "synthetic" | "rcaeval_re3_ob"
    std::string scenario_name;
    std::string title;
    std::string status = "ingesting";
    std::string severity = "SEV1";
    std::string fault_started_at;
    std::string window_start;
    std::string window_end;
    std::vector<std::string> affected_services;
    int raw_log_count = 0;
    int dedup_cluster_count = 0;
    std::optional<nlohmann::json> ground_truth;
    nlohmann::json metadata = nlohmann::json::object();
};

struct LogRecord {
    std::string log_id;
    std::string incident_id;
    std::string ts;
    std::string service;
    std::string severity;
    std::optional<std::string> trace_id;
    std::optional<std::string> span_id;
    std::optional<std::string> host;
    std::string message;
    std::optional<std::string> template_id;
    std::optional<std::string> cluster_id;
    nlohmann::json attributes = nlohmann::json::object();
};

struct LogCluster {
    std::string cluster_id;
    std::string incident_id;
    std::string service;
    std::string severity;
    std::string template_str;
    std::string template_hash;
    int occurrence_count = 0;
    std::string first_seen;
    std::string last_seen;
    std::optional<std::string> sample_log_id;
    std::string sample_message;
    double anomaly_score = 0.0;
    nlohmann::json tokens_sample = nlohmann::json::array();
};

struct MetricPoint {
    std::string metric_window_id;
    std::string incident_id;
    std::string ts;
    std::string service;
    std::string metric_name;
    double value = 0.0;
    std::string unit;
    bool is_anomaly = false;
    nlohmann::json labels = nlohmann::json::object();
};

struct TraceSpan {
    std::string span_id;
    std::string incident_id;
    std::string trace_id;
    std::optional<std::string> parent_span_id;
    std::string service;
    std::string operation_name;
    std::string start_ts;
    double duration_ms = 0.0;
    std::string status_code = "OK";
    bool is_error = false;
    std::optional<std::string> error_message;
    nlohmann::json tags = nlohmann::json::object();
};

struct DeployEvent {
    std::string deploy_id;
    std::string incident_id;
    std::string ts;
    std::string service;
    std::string event_type = "release";
    std::string version;
    std::optional<std::string> prev_version;
    std::optional<std::string> actor;
    std::optional<std::string> commit_sha;
    std::string diff_summary;
    nlohmann::json metadata = nlohmann::json::object();
};

struct ToolCallRecord {
    std::string incident_id;
    int step_index = 0;
    std::string step_type = "tool_call";
    std::string tool_name;
    nlohmann::json tool_args = nlohmann::json::object();
    nlohmann::json tool_result_summary = nlohmann::json::object();
    std::vector<std::string> returned_evidence_ids;
    std::string llm_provider;
    std::string llm_model;
    int prompt_tokens = 0;
    int completion_tokens = 0;
    double estimated_cost_usd = 0.0;
    int latency_ms = 0;
    std::string status = "ok";
    std::optional<std::string> error_message;
};

struct RcaClaim {
    std::string claim;
    std::vector<std::string> evidence_ids;
};

struct RcaTimelineEntry {
    std::string ts;
    std::string service;
    std::string event;
    std::vector<std::string> evidence_ids;
};

struct RcaReport {
    std::string report_id;
    std::string incident_id;
    std::string root_cause_service;
    std::string root_cause_summary;
    double confidence_score = 0.0;
    std::vector<RcaTimelineEntry> timeline;
    std::vector<RcaClaim> claims;
    nlohmann::json recommended_mitigation = nlohmann::json::object();
    bool verified = false;
    std::vector<std::string> hallucinated_ids;
    double citation_precision = 0.0;
    int retry_count = 0;
    int total_tool_calls = 0;
    int total_prompt_tokens = 0;
    int total_completion_tokens = 0;
    double total_cost_usd = 0.0;
    int total_latency_ms = 0;
};

struct VerificationResult {
    bool valid = false;
    std::vector<std::string> schema_errors;
    std::vector<std::string> hallucinated_ids;
    int total_citations = 0;
    int verified_citations = 0;
    double citation_precision = 0.0;
};

struct LogSearchQuery {
    std::string incident_id;
    std::optional<std::string> service;
    std::optional<std::string> severity;
    std::optional<std::string> query;
    std::optional<std::string> start_ts;
    std::optional<std::string> end_ts;
    int limit = 20;  // Clamped to [1, 50]
};

struct MetricQuery {
    std::string incident_id;
    std::optional<std::string> service;
    std::optional<std::string> metric_name;
    std::optional<std::string> start_ts;
    std::optional<std::string> end_ts;
    bool only_anomalies = false;
};

struct MetricWindowSummary {
    std::string metric_window_id;
    std::string service;
    std::string metric_name;
    std::string unit;
    std::string window_start;
    std::string window_end;
    double min_val = 0.0;
    double max_val = 0.0;
    double avg_val = 0.0;
    double p95_val = 0.0;
    int sample_count = 0;
    bool any_anomaly = false;
};

struct TraceSearchQuery {
    std::string incident_id;
    std::optional<std::string> service;
    std::optional<std::string> start_ts;
    std::optional<std::string> end_ts;
    int limit = 10;  // Clamped to [1, 50]
};

struct ErrorTraceSummary {
    std::string trace_id;
    std::string root_service;
    std::string root_operation;
    std::string start_ts;
    double total_duration_ms = 0.0;
    int span_count = 0;
    int error_span_count = 0;
    std::vector<std::string> error_span_ids;
};

struct DeployQuery {
    std::string incident_id;
    std::optional<std::string> service;
    std::optional<std::string> anchor_ts;
    int window_minutes = 60;  // Clamped to [1, 1440]
};

struct IngestionStats {
    std::string incident_id;
    std::string stream_key;
    int raw_log_count = 0;
    int cluster_count = 0;
    double compression_ratio = 0.0;
    int metric_count = 0;
    int span_count = 0;
    int deploy_count = 0;
    long long publish_ms = 0;
    long long consume_ms = 0;
    long long cluster_ms = 0;
    long long db_write_ms = 0;
    long long total_ms = 0;
};

inline void to_json(nlohmann::json& j, const RcaClaim& c) {
    j = nlohmann::json{{"claim", c.claim}, {"evidence_ids", c.evidence_ids}};
}

inline void from_json(const nlohmann::json& j, RcaClaim& c) {
    j.at("claim").get_to(c.claim);
    j.at("evidence_ids").get_to(c.evidence_ids);
}

inline void to_json(nlohmann::json& j, const RcaTimelineEntry& t) {
    j = nlohmann::json{
        {"ts", t.ts},
        {"service", t.service},
        {"event", t.event},
        {"evidence_ids", t.evidence_ids},
    };
}

inline void from_json(const nlohmann::json& j, RcaTimelineEntry& t) {
    j.at("ts").get_to(t.ts);
    j.at("service").get_to(t.service);
    j.at("event").get_to(t.event);
    j.at("evidence_ids").get_to(t.evidence_ids);
}

inline void to_json(nlohmann::json& j, const RcaReport& r) {
    j = nlohmann::json{
        {"report_id", r.report_id},
        {"incident_id", r.incident_id},
        {"root_cause_service", r.root_cause_service},
        {"root_cause_summary", r.root_cause_summary},
        {"confidence_score", r.confidence_score},
        {"timeline", r.timeline},
        {"claims", r.claims},
        {"recommended_mitigation", r.recommended_mitigation},
        {"verified", r.verified},
        {"hallucinated_ids", r.hallucinated_ids},
        {"citation_precision", r.citation_precision},
        {"retry_count", r.retry_count},
        {"total_tool_calls", r.total_tool_calls},
        {"total_prompt_tokens", r.total_prompt_tokens},
        {"total_completion_tokens", r.total_completion_tokens},
        {"total_cost_usd", r.total_cost_usd},
        {"total_latency_ms", r.total_latency_ms},
    };
}

}  // namespace rca::core
