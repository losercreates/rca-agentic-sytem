#pragma once

#include <optional>
#include <string>
#include <vector>

#include "rca/core/types.hpp"
#include "rca/db/pg_client.hpp"

namespace rca::db {

/// Parameterized PostgreSQL 16 repository for telemetry ingestion and Phase 3 read-only queries.
class TelemetryRepo {
public:
    explicit TelemetryRepo(PgClient& pg);

    /// Persists an incident, its Drain clusters, raw logs, metrics, spans, and deploys
    /// inside a single atomic transaction (idempotent on re-ingestion).
    void persist_ingested_incident(const core::Incident& incident,
                                   const std::vector<core::LogCluster>& clusters,
                                   const std::vector<core::LogRecord>& logs,
                                   const std::vector<core::MetricPoint>& metrics,
                                   const std::vector<core::TraceSpan>& spans,
                                   const std::vector<core::DeployEvent>& deploys);

    [[nodiscard]] std::optional<core::Incident> get_incident(const std::string& incident_id);

    [[nodiscard]] std::vector<core::Incident> list_incidents(
        const std::optional<std::string>& source = std::nullopt);

    [[nodiscard]] std::vector<core::LogCluster> get_top_log_clusters(
        const std::string& incident_id,
        int limit = 20);

    [[nodiscard]] std::vector<core::LogRecord> search_logs(const core::LogSearchQuery& query);

    [[nodiscard]] std::vector<core::MetricWindowSummary> query_metrics(
        const core::MetricQuery& query);

    [[nodiscard]] std::vector<core::ErrorTraceSummary> list_error_traces(
        const core::TraceSearchQuery& query);

    [[nodiscard]] std::vector<core::TraceSpan> get_trace(const std::string& incident_id,
                                                         const std::string& trace_id);

    [[nodiscard]] std::vector<core::DeployEvent> get_recent_deploys(
        const core::DeployQuery& query);

    /// Looks up a single cited evidence record by prefix (log_, span_, mw_, dep_) for Replay UI drill-down.
    [[nodiscard]] std::optional<nlohmann::json> get_evidence_by_id(
        const std::string& incident_id,
        const std::string& evidence_id);

    /// Returns top anomalous metric windows (with series points) for an incident overview.
    [[nodiscard]] nlohmann::json get_incident_anomaly_metrics(
        const std::string& incident_id,
        int limit = 24);

private:
    PgClient& pg_;
};

}  // namespace rca::db
