#include "rca/db/telemetry_repo.hpp"

#include <pqxx/pqxx>

#include <algorithm>
#include <stdexcept>
#include <string>
#include <vector>

namespace rca::db {
namespace {

int clamp_int(int val, int lo, int hi) {
    return std::max(lo, std::min(val, hi));
}

std::optional<std::string> opt_str_col(const pqxx::field& f) {
    if (f.is_null()) {
        return std::nullopt;
    }
    return f.as<std::string>();
}

}  // namespace

TelemetryRepo::TelemetryRepo(PgClient& pg) : pg_(pg) {}

void TelemetryRepo::persist_ingested_incident(const core::Incident& incident,
                                              const std::vector<core::LogCluster>& clusters,
                                              const std::vector<core::LogRecord>& logs,
                                              const std::vector<core::MetricPoint>& metrics,
                                              const std::vector<core::TraceSpan>& spans,
                                              const std::vector<core::DeployEvent>& deploys) {
    pqxx::work tx(pg_.raw_connection());

    const std::string services_json = nlohmann::json(incident.affected_services).dump();
    const std::optional<std::string> gt_json =
        incident.ground_truth.has_value()
            ? std::optional<std::string>(incident.ground_truth->dump())
            : std::nullopt;
    const std::string meta_json = incident.metadata.dump();

    tx.exec_params(
        "INSERT INTO incidents ("
        "  incident_id, source, scenario_name, title, status, severity,"
        "  fault_started_at, window_start, window_end, affected_services,"
        "  raw_log_count, dedup_cluster_count, ground_truth, metadata, updated_at"
        ") VALUES ("
        "  $1, $2, $3, $4, $5, $6,"
        "  $7::timestamptz, $8::timestamptz, $9::timestamptz,"
        "  ARRAY(SELECT jsonb_array_elements_text($10::jsonb)),"
        "  $11, $12, $13::jsonb, $14::jsonb, NOW()"
        ") ON CONFLICT (incident_id) DO UPDATE SET "
        "  title = EXCLUDED.title,"
        "  status = EXCLUDED.status,"
        "  severity = EXCLUDED.severity,"
        "  fault_started_at = EXCLUDED.fault_started_at,"
        "  window_start = EXCLUDED.window_start,"
        "  window_end = EXCLUDED.window_end,"
        "  affected_services = EXCLUDED.affected_services,"
        "  raw_log_count = EXCLUDED.raw_log_count,"
        "  dedup_cluster_count = EXCLUDED.dedup_cluster_count,"
        "  ground_truth = COALESCE(EXCLUDED.ground_truth, incidents.ground_truth),"
        "  metadata = EXCLUDED.metadata,"
        "  updated_at = NOW()",
        incident.incident_id,
        incident.source,
        incident.scenario_name,
        incident.title,
        incident.status,
        incident.severity,
        incident.fault_started_at,
        incident.window_start,
        incident.window_end,
        services_json,
        incident.raw_log_count,
        incident.dedup_cluster_count,
        gt_json,
        meta_json);

    // Replace clusters and metrics idempotently for this incident
    tx.exec_params("DELETE FROM log_clusters WHERE incident_id = $1", incident.incident_id);
    tx.exec_params("DELETE FROM metrics WHERE incident_id = $1", incident.incident_id);

    for (const auto& c : clusters) {
        tx.exec_params(
            "INSERT INTO log_clusters ("
            "  cluster_id, incident_id, service, severity, template, template_hash,"
            "  occurrence_count, first_seen, last_seen, sample_log_id, sample_message,"
            "  anomaly_score, tokens_sample"
            ") VALUES ("
            "  $1, $2, $3, $4, $5, $6, $7, $8::timestamptz, $9::timestamptz, $10, $11, $12, $13::jsonb"
            ") ON CONFLICT (incident_id, service, severity, template_hash) DO UPDATE SET "
            "  occurrence_count = EXCLUDED.occurrence_count,"
            "  first_seen = EXCLUDED.first_seen,"
            "  last_seen = EXCLUDED.last_seen,"
            "  anomaly_score = EXCLUDED.anomaly_score,"
            "  tokens_sample = EXCLUDED.tokens_sample",
            c.cluster_id,
            c.incident_id,
            c.service,
            c.severity,
            c.template_str,
            c.template_hash,
            c.occurrence_count,
            c.first_seen,
            c.last_seen,
            c.sample_log_id,
            c.sample_message,
            c.anomaly_score,
            c.tokens_sample.dump());
    }

    for (const auto& l : logs) {
        tx.exec_params(
            "INSERT INTO logs ("
            "  log_id, incident_id, ts, service, severity, trace_id, span_id, host,"
            "  message, template_id, cluster_id, attributes"
            ") VALUES ("
            "  $1, $2, $3::timestamptz, $4, $5, $6, $7, $8, $9, $10, $11, $12::jsonb"
            ") ON CONFLICT (log_id) DO UPDATE SET "
            "  template_id = EXCLUDED.template_id,"
            "  cluster_id = EXCLUDED.cluster_id",
            l.log_id,
            l.incident_id,
            l.ts,
            l.service,
            l.severity,
            l.trace_id,
            l.span_id,
            l.host,
            l.message,
            l.template_id,
            l.cluster_id,
            l.attributes.dump());
    }

    for (const auto& m : metrics) {
        tx.exec_params(
            "INSERT INTO metrics ("
            "  metric_window_id, incident_id, ts, service, metric_name, value, unit, is_anomaly, labels"
            ") VALUES ("
            "  $1, $2, $3::timestamptz, $4, $5, $6, $7, $8, $9::jsonb"
            ")",
            m.metric_window_id,
            m.incident_id,
            m.ts,
            m.service,
            m.metric_name,
            m.value,
            m.unit,
            m.is_anomaly,
            m.labels.dump());
    }

    for (const auto& s : spans) {
        tx.exec_params(
            "INSERT INTO trace_spans ("
            "  span_id, incident_id, trace_id, parent_span_id, service, operation_name,"
            "  start_ts, duration_ms, status_code, is_error, error_message, tags"
            ") VALUES ("
            "  $1, $2, $3, $4, $5, $6, $7::timestamptz, $8, $9, $10, $11, $12::jsonb"
            ") ON CONFLICT (span_id) DO NOTHING",
            s.span_id,
            s.incident_id,
            s.trace_id,
            s.parent_span_id,
            s.service,
            s.operation_name,
            s.start_ts,
            s.duration_ms,
            s.status_code,
            s.is_error,
            s.error_message,
            s.tags.dump());
    }

    for (const auto& d : deploys) {
        tx.exec_params(
            "INSERT INTO deploys ("
            "  deploy_id, incident_id, ts, service, event_type, version, prev_version,"
            "  actor, commit_sha, diff_summary, metadata"
            ") VALUES ("
            "  $1, $2, $3::timestamptz, $4, $5, $6, $7, $8, $9, $10, $11::jsonb"
            ") ON CONFLICT (deploy_id) DO NOTHING",
            d.deploy_id,
            d.incident_id,
            d.ts,
            d.service,
            d.event_type,
            d.version,
            d.prev_version,
            d.actor,
            d.commit_sha,
            d.diff_summary,
            d.metadata.dump());
    }

    tx.commit();
}

std::optional<core::Incident> TelemetryRepo::get_incident(const std::string& incident_id) {
    pqxx::read_transaction tx(pg_.raw_connection());
    const auto res = tx.exec_params(
        "SELECT incident_id, source, scenario_name, title, status, severity,"
        "  to_char(fault_started_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"
        "  to_char(window_start AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"
        "  to_char(window_end AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"
        "  array_to_json(affected_services)::text,"
        "  raw_log_count, dedup_cluster_count,"
        "  ground_truth::text, metadata::text "
        "FROM incidents WHERE incident_id = $1",
        incident_id);
    if (res.empty()) {
        return std::nullopt;
    }
    const auto& r = res[0];
    core::Incident inc;
    inc.incident_id = r[0].as<std::string>();
    inc.source = r[1].as<std::string>();
    inc.scenario_name = r[2].as<std::string>();
    inc.title = r[3].as<std::string>();
    inc.status = r[4].as<std::string>();
    inc.severity = r[5].as<std::string>();
    inc.fault_started_at = r[6].as<std::string>();
    inc.window_start = r[7].as<std::string>();
    inc.window_end = r[8].as<std::string>();
    inc.affected_services = nlohmann::json::parse(r[9].as<std::string>()).get<std::vector<std::string>>();
    inc.raw_log_count = r[10].as<int>();
    inc.dedup_cluster_count = r[11].as<int>();
    if (!r[12].is_null()) {
        inc.ground_truth = nlohmann::json::parse(r[12].as<std::string>());
    }
    inc.metadata = nlohmann::json::parse(r[13].as<std::string>());
    return inc;
}

std::vector<core::Incident> TelemetryRepo::list_incidents(
    const std::optional<std::string>& source) {
    pqxx::read_transaction tx(pg_.raw_connection());
    const auto res = tx.exec_params(
        "SELECT incident_id, source, scenario_name, title, status, severity,"
        "  to_char(fault_started_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"
        "  to_char(window_start AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"
        "  to_char(window_end AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"
        "  array_to_json(affected_services)::text,"
        "  raw_log_count, dedup_cluster_count,"
        "  ground_truth::text, metadata::text "
        "FROM incidents "
        "WHERE ($1::text IS NULL OR source = $1) "
        "ORDER BY source ASC, incident_id ASC",
        source);

    std::vector<core::Incident> out;
    out.reserve(res.size());
    for (const auto& r : res) {
        core::Incident inc;
        inc.incident_id = r[0].as<std::string>();
        inc.source = r[1].as<std::string>();
        inc.scenario_name = r[2].as<std::string>();
        inc.title = r[3].as<std::string>();
        inc.status = r[4].as<std::string>();
        inc.severity = r[5].as<std::string>();
        inc.fault_started_at = r[6].as<std::string>();
        inc.window_start = r[7].as<std::string>();
        inc.window_end = r[8].as<std::string>();
        inc.affected_services =
            nlohmann::json::parse(r[9].as<std::string>()).get<std::vector<std::string>>();
        inc.raw_log_count = r[10].as<int>();
        inc.dedup_cluster_count = r[11].as<int>();
        if (!r[12].is_null()) {
            inc.ground_truth = nlohmann::json::parse(r[12].as<std::string>());
        }
        inc.metadata = nlohmann::json::parse(r[13].as<std::string>());
        out.push_back(std::move(inc));
    }
    return out;
}

std::vector<core::LogCluster> TelemetryRepo::get_top_log_clusters(const std::string& incident_id,
                                                                  int limit) {
    pqxx::read_transaction tx(pg_.raw_connection());
    const int safe_limit = clamp_int(limit, 1, 100);
    const auto res = tx.exec_params(
        "SELECT cluster_id, incident_id, service, severity, template, template_hash,"
        "  occurrence_count,"
        "  to_char(first_seen AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"
        "  to_char(last_seen AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"
        "  sample_log_id, sample_message, anomaly_score, tokens_sample::text "
        "FROM log_clusters "
        "WHERE incident_id = $1 "
        "ORDER BY anomaly_score DESC, occurrence_count DESC "
        "LIMIT $2",
        incident_id, safe_limit);

    std::vector<core::LogCluster> out;
    out.reserve(res.size());
    for (const auto& r : res) {
        core::LogCluster c;
        c.cluster_id = r[0].as<std::string>();
        c.incident_id = r[1].as<std::string>();
        c.service = r[2].as<std::string>();
        c.severity = r[3].as<std::string>();
        c.template_str = r[4].as<std::string>();
        c.template_hash = r[5].as<std::string>();
        c.occurrence_count = r[6].as<int>();
        c.first_seen = r[7].as<std::string>();
        c.last_seen = r[8].as<std::string>();
        c.sample_log_id = opt_str_col(r[9]);
        c.sample_message = r[10].as<std::string>();
        c.anomaly_score = r[11].as<double>();
        c.tokens_sample = nlohmann::json::parse(r[12].as<std::string>());
        out.push_back(std::move(c));
    }
    return out;
}

std::vector<core::LogRecord> TelemetryRepo::search_logs(const core::LogSearchQuery& q) {
    pqxx::read_transaction tx(pg_.raw_connection());
    const int safe_limit = clamp_int(q.limit, 1, 50);
    const auto res = tx.exec_params(
        "SELECT log_id, incident_id,"
        "  to_char(ts AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"
        "  service, severity, trace_id, span_id, host, message, template_id, cluster_id,"
        "  attributes::text "
        "FROM logs "
        "WHERE incident_id = $1 "
        "  AND ($2::text IS NULL OR service = $2) "
        "  AND ($3::text IS NULL OR severity = $3) "
        "  AND ($4::text IS NULL OR message ILIKE '%' || $4 || '%') "
        "  AND ($5::timestamptz IS NULL OR ts >= $5::timestamptz) "
        "  AND ($6::timestamptz IS NULL OR ts <= $6::timestamptz) "
        "ORDER BY ts DESC "
        "LIMIT $7",
        q.incident_id, q.service, q.severity, q.query, q.start_ts, q.end_ts, safe_limit);

    std::vector<core::LogRecord> out;
    out.reserve(res.size());
    for (const auto& r : res) {
        core::LogRecord rec;
        rec.log_id = r[0].as<std::string>();
        rec.incident_id = r[1].as<std::string>();
        rec.ts = r[2].as<std::string>();
        rec.service = r[3].as<std::string>();
        rec.severity = r[4].as<std::string>();
        rec.trace_id = opt_str_col(r[5]);
        rec.span_id = opt_str_col(r[6]);
        rec.host = opt_str_col(r[7]);
        rec.message = r[8].as<std::string>();
        rec.template_id = opt_str_col(r[9]);
        rec.cluster_id = opt_str_col(r[10]);
        rec.attributes = nlohmann::json::parse(r[11].as<std::string>());
        out.push_back(std::move(rec));
    }
    return out;
}

std::vector<core::MetricWindowSummary> TelemetryRepo::query_metrics(const core::MetricQuery& q) {
    pqxx::read_transaction tx(pg_.raw_connection());
    const auto res = tx.exec_params(
        "SELECT metric_window_id, service, metric_name, MAX(unit),"
        "  to_char(MIN(ts) AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"
        "  to_char(MAX(ts) AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"
        "  MIN(value), MAX(value), AVG(value),"
        "  PERCENTILE_CONT(0.95) WITHIN GROUP (ORDER BY value),"
        "  COUNT(*), BOOL_OR(is_anomaly) "
        "FROM metrics "
        "WHERE incident_id = $1 "
        "  AND ($2::text IS NULL OR service = $2) "
        "  AND ($3::text IS NULL OR metric_name = $3) "
        "  AND ($4::timestamptz IS NULL OR ts >= $4::timestamptz) "
        "  AND ($5::timestamptz IS NULL OR ts <= $5::timestamptz) "
        "GROUP BY metric_window_id, service, metric_name "
        "HAVING (NOT $6::boolean OR BOOL_OR(is_anomaly)) "
        "ORDER BY MIN(ts) ASC, service ASC, metric_name ASC "
        "LIMIT 100",
        q.incident_id, q.service, q.metric_name, q.start_ts, q.end_ts, q.only_anomalies);

    std::vector<core::MetricWindowSummary> out;
    out.reserve(res.size());
    for (const auto& r : res) {
        core::MetricWindowSummary mw;
        mw.metric_window_id = r[0].as<std::string>();
        mw.service = r[1].as<std::string>();
        mw.metric_name = r[2].as<std::string>();
        mw.unit = r[3].as<std::string>();
        mw.window_start = r[4].as<std::string>();
        mw.window_end = r[5].as<std::string>();
        mw.min_val = r[6].as<double>();
        mw.max_val = r[7].as<double>();
        mw.avg_val = r[8].as<double>();
        mw.p95_val = r[9].as<double>();
        mw.sample_count = r[10].as<int>();
        mw.any_anomaly = r[11].as<bool>();
        out.push_back(std::move(mw));
    }
    return out;
}

std::vector<core::ErrorTraceSummary> TelemetryRepo::list_error_traces(
    const core::TraceSearchQuery& q) {
    pqxx::read_transaction tx(pg_.raw_connection());
    const int safe_limit = clamp_int(q.limit, 1, 50);
    const auto res = tx.exec_params(
        "WITH matching_traces AS ("
        "  SELECT DISTINCT trace_id FROM trace_spans "
        "  WHERE incident_id = $1 AND is_error = TRUE "
        "    AND ($2::text IS NULL OR service = $2) "
        "    AND ($3::timestamptz IS NULL OR start_ts >= $3::timestamptz) "
        "    AND ($4::timestamptz IS NULL OR start_ts <= $4::timestamptz)"
        ") "
        "SELECT s.trace_id,"
        "  COALESCE((ARRAY_AGG(s.service ORDER BY s.start_ts ASC) FILTER (WHERE s.parent_span_id IS NULL))[1],"
        "           (ARRAY_AGG(s.service ORDER BY s.start_ts ASC))[1]),"
        "  COALESCE((ARRAY_AGG(s.operation_name ORDER BY s.start_ts ASC) FILTER (WHERE s.parent_span_id IS NULL))[1],"
        "           (ARRAY_AGG(s.operation_name ORDER BY s.start_ts ASC))[1]),"
        "  to_char(MIN(s.start_ts) AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"
        "  MAX(s.duration_ms),"
        "  COUNT(*),"
        "  COUNT(*) FILTER (WHERE s.is_error),"
        "  COALESCE(array_to_json(ARRAY_AGG(s.span_id ORDER BY s.start_ts ASC) FILTER (WHERE s.is_error))::text, '[]') "
        "FROM trace_spans s "
        "JOIN matching_traces mt ON mt.trace_id = s.trace_id "
        "WHERE s.incident_id = $1 "
        "GROUP BY s.trace_id "
        "ORDER BY MIN(s.start_ts) DESC "
        "LIMIT $5",
        q.incident_id, q.service, q.start_ts, q.end_ts, safe_limit);

    std::vector<core::ErrorTraceSummary> out;
    out.reserve(res.size());
    for (const auto& r : res) {
        core::ErrorTraceSummary t;
        t.trace_id = r[0].as<std::string>();
        t.root_service = r[1].as<std::string>();
        t.root_operation = r[2].as<std::string>();
        t.start_ts = r[3].as<std::string>();
        t.total_duration_ms = r[4].as<double>();
        t.span_count = r[5].as<int>();
        t.error_span_count = r[6].as<int>();
        t.error_span_ids = nlohmann::json::parse(r[7].as<std::string>()).get<std::vector<std::string>>();
        out.push_back(std::move(t));
    }
    return out;
}

std::vector<core::TraceSpan> TelemetryRepo::get_trace(const std::string& incident_id,
                                                      const std::string& trace_id) {
    pqxx::read_transaction tx(pg_.raw_connection());
    const auto res = tx.exec_params(
        "SELECT span_id, incident_id, trace_id, parent_span_id, service, operation_name,"
        "  to_char(start_ts AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"
        "  duration_ms, status_code, is_error, error_message, tags::text "
        "FROM trace_spans "
        "WHERE incident_id = $1 AND trace_id = $2 "
        "ORDER BY start_ts ASC, span_id ASC",
        incident_id, trace_id);

    std::vector<core::TraceSpan> out;
    out.reserve(res.size());
    for (const auto& r : res) {
        core::TraceSpan s;
        s.span_id = r[0].as<std::string>();
        s.incident_id = r[1].as<std::string>();
        s.trace_id = r[2].as<std::string>();
        s.parent_span_id = opt_str_col(r[3]);
        s.service = r[4].as<std::string>();
        s.operation_name = r[5].as<std::string>();
        s.start_ts = r[6].as<std::string>();
        s.duration_ms = r[7].as<double>();
        s.status_code = r[8].as<std::string>();
        s.is_error = r[9].as<bool>();
        s.error_message = opt_str_col(r[10]);
        s.tags = nlohmann::json::parse(r[11].as<std::string>());
        out.push_back(std::move(s));
    }
    return out;
}

std::vector<core::DeployEvent> TelemetryRepo::get_recent_deploys(const core::DeployQuery& q) {
    pqxx::read_transaction tx(pg_.raw_connection());
    const int safe_window = clamp_int(q.window_minutes, 1, 1440);
    const auto res = tx.exec_params(
        "SELECT deploy_id, incident_id,"
        "  to_char(ts AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"
        "  service, event_type, version, prev_version, actor, commit_sha, diff_summary, metadata::text "
        "FROM deploys "
        "WHERE incident_id = $1 "
        "  AND ($2::text IS NULL OR service = $2) "
        "  AND ($3::timestamptz IS NULL OR ("
        "    ts <= $3::timestamptz AND ts >= $3::timestamptz - ($4::int * INTERVAL '1 minute')"
        "  )) "
        "ORDER BY ts DESC "
        "LIMIT 50",
        q.incident_id, q.service, q.anchor_ts, safe_window);

    std::vector<core::DeployEvent> out;
    out.reserve(res.size());
    for (const auto& r : res) {
        core::DeployEvent d;
        d.deploy_id = r[0].as<std::string>();
        d.incident_id = r[1].as<std::string>();
        d.ts = r[2].as<std::string>();
        d.service = r[3].as<std::string>();
        d.event_type = r[4].as<std::string>();
        d.version = r[5].as<std::string>();
        d.prev_version = opt_str_col(r[6]);
        d.actor = opt_str_col(r[7]);
        d.commit_sha = opt_str_col(r[8]);
        d.diff_summary = r[9].as<std::string>();
        d.metadata = nlohmann::json::parse(r[10].as<std::string>());
        out.push_back(std::move(d));
    }
    return out;
}

std::optional<nlohmann::json> TelemetryRepo::get_evidence_by_id(const std::string& incident_id,
                                                                const std::string& evidence_id) {
    pqxx::read_transaction tx(pg_.raw_connection());

    if (evidence_id.rfind("log_", 0) == 0) {
        const auto res = tx.exec_params(
            "SELECT log_id, incident_id,"
            "  to_char(ts AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"
            "  service, severity, trace_id, span_id, host, message, template_id, cluster_id,"
            "  attributes::text "
            "FROM logs WHERE incident_id = $1 AND log_id = $2",
            incident_id, evidence_id);
        if (res.empty()) return std::nullopt;
        const auto& r = res[0];
        return nlohmann::json{
            {"type", "log"},
            {"evidence_id", evidence_id},
            {"data", {
                {"log_id", r[0].as<std::string>()},
                {"incident_id", r[1].as<std::string>()},
                {"ts", r[2].as<std::string>()},
                {"service", r[3].as<std::string>()},
                {"severity", r[4].as<std::string>()},
                {"trace_id", opt_str_col(r[5]).value_or("")},
                {"span_id", opt_str_col(r[6]).value_or("")},
                {"host", opt_str_col(r[7]).value_or("")},
                {"message", r[8].as<std::string>()},
                {"template_id", opt_str_col(r[9]).value_or("")},
                {"cluster_id", opt_str_col(r[10]).value_or("")},
                {"attributes", nlohmann::json::parse(r[11].as<std::string>())},
            }},
        };
    }

    if (evidence_id.rfind("span_", 0) == 0) {
        const auto res = tx.exec_params(
            "SELECT span_id, incident_id, trace_id, parent_span_id, service, operation_name,"
            "  to_char(start_ts AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"
            "  duration_ms, status_code, is_error, error_message, tags::text "
            "FROM trace_spans WHERE incident_id = $1 AND span_id = $2",
            incident_id, evidence_id);
        if (res.empty()) return std::nullopt;
        const auto& r = res[0];
        return nlohmann::json{
            {"type", "span"},
            {"evidence_id", evidence_id},
            {"data", {
                {"span_id", r[0].as<std::string>()},
                {"incident_id", r[1].as<std::string>()},
                {"trace_id", r[2].as<std::string>()},
                {"parent_span_id", opt_str_col(r[3]).value_or("")},
                {"service", r[4].as<std::string>()},
                {"operation_name", r[5].as<std::string>()},
                {"start_ts", r[6].as<std::string>()},
                {"duration_ms", r[7].as<double>()},
                {"status_code", r[8].as<std::string>()},
                {"is_error", r[9].as<bool>()},
                {"error_message", opt_str_col(r[10]).value_or("")},
                {"tags", nlohmann::json::parse(r[11].as<std::string>())},
            }},
        };
    }

    if (evidence_id.rfind("mw_", 0) == 0) {
        const auto sum = tx.exec_params(
            "SELECT metric_window_id, service, metric_name, MAX(unit),"
            "  to_char(MIN(ts) AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"
            "  to_char(MAX(ts) AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"
            "  MIN(value), MAX(value), AVG(value),"
            "  PERCENTILE_CONT(0.95) WITHIN GROUP (ORDER BY value),"
            "  COUNT(*), BOOL_OR(is_anomaly) "
            "FROM metrics WHERE incident_id = $1 AND metric_window_id = $2 "
            "GROUP BY metric_window_id, service, metric_name",
            incident_id, evidence_id);
        if (sum.empty()) return std::nullopt;
        const auto& r = sum[0];

        const auto pts = tx.exec_params(
            "SELECT to_char(ts AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"
            "  value, is_anomaly "
            "FROM metrics WHERE incident_id = $1 AND metric_window_id = $2 "
            "ORDER BY ts ASC LIMIT 120",
            incident_id, evidence_id);
        nlohmann::json series = nlohmann::json::array();
        for (const auto& p : pts) {
            series.push_back({
                {"ts", p[0].as<std::string>()},
                {"value", p[1].as<double>()},
                {"is_anomaly", p[2].as<bool>()},
            });
        }
        return nlohmann::json{
            {"type", "metric_window"},
            {"evidence_id", evidence_id},
            {"data", {
                {"metric_window_id", r[0].as<std::string>()},
                {"service", r[1].as<std::string>()},
                {"metric_name", r[2].as<std::string>()},
                {"unit", r[3].as<std::string>()},
                {"window_start", r[4].as<std::string>()},
                {"window_end", r[5].as<std::string>()},
                {"min", r[6].as<double>()},
                {"max", r[7].as<double>()},
                {"avg", r[8].as<double>()},
                {"p95", r[9].as<double>()},
                {"sample_count", r[10].as<int>()},
                {"any_anomaly", r[11].as<bool>()},
                {"points", std::move(series)},
            }},
        };
    }

    if (evidence_id.rfind("dep_", 0) == 0) {
        const auto res = tx.exec_params(
            "SELECT deploy_id, incident_id,"
            "  to_char(ts AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"
            "  service, event_type, version, prev_version, actor, commit_sha, diff_summary, metadata::text "
            "FROM deploys WHERE incident_id = $1 AND deploy_id = $2",
            incident_id, evidence_id);
        if (res.empty()) return std::nullopt;
        const auto& r = res[0];
        return nlohmann::json{
            {"type", "deploy"},
            {"evidence_id", evidence_id},
            {"data", {
                {"deploy_id", r[0].as<std::string>()},
                {"incident_id", r[1].as<std::string>()},
                {"ts", r[2].as<std::string>()},
                {"service", r[3].as<std::string>()},
                {"event_type", r[4].as<std::string>()},
                {"version", r[5].as<std::string>()},
                {"prev_version", opt_str_col(r[6]).value_or("")},
                {"actor", opt_str_col(r[7]).value_or("")},
                {"commit_sha", opt_str_col(r[8]).value_or("")},
                {"diff_summary", r[9].as<std::string>()},
                {"metadata", nlohmann::json::parse(r[10].as<std::string>())},
            }},
        };
    }

    return std::nullopt;
}

nlohmann::json TelemetryRepo::get_incident_anomaly_metrics(const std::string& incident_id,
                                                           int limit) {
    pqxx::read_transaction tx(pg_.raw_connection());
    const int safe_limit = clamp_int(limit, 1, 60);
    const auto res = tx.exec_params(
        "SELECT metric_window_id, service, metric_name, MAX(unit),"
        "  to_char(MIN(ts) AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"
        "  to_char(MAX(ts) AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"
        "  MIN(value), MAX(value), AVG(value),"
        "  PERCENTILE_CONT(0.95) WITHIN GROUP (ORDER BY value),"
        "  COUNT(*), BOOL_OR(is_anomaly) "
        "FROM metrics WHERE incident_id = $1 "
        "GROUP BY metric_window_id, service, metric_name "
        "ORDER BY BOOL_OR(is_anomaly) DESC, MIN(ts) ASC "
        "LIMIT $2",
        incident_id, safe_limit);

    nlohmann::json arr = nlohmann::json::array();
    for (const auto& r : res) {
        arr.push_back({
            {"metric_window_id", r[0].as<std::string>()},
            {"service", r[1].as<std::string>()},
            {"metric_name", r[2].as<std::string>()},
            {"unit", r[3].as<std::string>()},
            {"window_start", r[4].as<std::string>()},
            {"window_end", r[5].as<std::string>()},
            {"min", r[6].as<double>()},
            {"max", r[7].as<double>()},
            {"avg", r[8].as<double>()},
            {"p95", r[9].as<double>()},
            {"sample_count", r[10].as<int>()},
            {"any_anomaly", r[11].as<bool>()},
        });
    }
    return arr;
}

}  // namespace rca::db
