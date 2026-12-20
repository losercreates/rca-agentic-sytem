#include "rca/ingest/stream_ingestor.hpp"

#include <chrono>
#include <stdexcept>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace rca::ingest {
namespace {

using Clock = std::chrono::steady_clock;

long long elapsed_ms(Clock::time_point start, Clock::time_point end) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();
}

nlohmann::json incident_to_json(const core::Incident& inc) {
    nlohmann::json j{
        {"incident_id", inc.incident_id},
        {"source", inc.source},
        {"scenario_name", inc.scenario_name},
        {"title", inc.title},
        {"severity", inc.severity},
        {"fault_started_at", inc.fault_started_at},
        {"window_start", inc.window_start},
        {"window_end", inc.window_end},
        {"affected_services", inc.affected_services},
        {"raw_log_count", inc.raw_log_count},
        {"metadata", inc.metadata},
    };
    if (inc.ground_truth.has_value()) {
        j["ground_truth"] = *inc.ground_truth;
    }
    return j;
}

core::Incident incident_from_json(const nlohmann::json& j) {
    core::Incident inc;
    inc.incident_id = j.at("incident_id").get<std::string>();
    inc.source = j.at("source").get<std::string>();
    inc.scenario_name = j.at("scenario_name").get<std::string>();
    inc.title = j.at("title").get<std::string>();
    inc.severity = j.at("severity").get<std::string>();
    inc.fault_started_at = j.at("fault_started_at").get<std::string>();
    inc.window_start = j.at("window_start").get<std::string>();
    inc.window_end = j.at("window_end").get<std::string>();
    if (j.contains("affected_services")) {
        inc.affected_services = j.at("affected_services").get<std::vector<std::string>>();
    }
    inc.raw_log_count = j.value("raw_log_count", 0);
    if (j.contains("metadata")) {
        inc.metadata = j.at("metadata");
    }
    if (j.contains("ground_truth") && !j.at("ground_truth").is_null()) {
        inc.ground_truth = j.at("ground_truth");
    }
    return inc;
}

}  // namespace

StreamIngestor::StreamIngestor(redis::RedisClient& redis,
                               db::TelemetryRepo& repo,
                               DrainClusterer clusterer)
    : redis_(redis), repo_(repo), clusterer_(clusterer) {}

std::string StreamIngestor::default_stream_key(const std::string& incident_id) {
    return "rca:ingest:" + incident_id;
}

long long StreamIngestor::publish_bundle(const IncidentBundle& bundle,
                                         const std::string& stream_key) {
    const auto t0 = Clock::now();
    std::vector<std::vector<std::pair<std::string, std::string>>> entries;
    entries.reserve(2 + bundle.logs.size() + bundle.metrics.size() + bundle.spans.size() +
                    bundle.deploys.size());

    entries.push_back({{"type", "incident_meta"}, {"payload", incident_to_json(bundle.incident).dump()}});

    for (const auto& l : bundle.logs) {
        nlohmann::json j{
            {"log_id", l.log_id},
            {"incident_id", l.incident_id},
            {"ts", l.ts},
            {"service", l.service},
            {"severity", l.severity},
            {"message", l.message},
            {"attributes", l.attributes},
        };
        if (l.trace_id) j["trace_id"] = *l.trace_id;
        if (l.span_id) j["span_id"] = *l.span_id;
        if (l.host) j["host"] = *l.host;
        entries.push_back({{"type", "log"}, {"payload", j.dump()}});
    }

    for (const auto& m : bundle.metrics) {
        nlohmann::json j{
            {"metric_window_id", m.metric_window_id},
            {"incident_id", m.incident_id},
            {"ts", m.ts},
            {"service", m.service},
            {"metric_name", m.metric_name},
            {"value", m.value},
            {"unit", m.unit},
            {"is_anomaly", m.is_anomaly},
            {"labels", m.labels},
        };
        entries.push_back({{"type", "metric"}, {"payload", j.dump()}});
    }

    for (const auto& s : bundle.spans) {
        nlohmann::json j{
            {"span_id", s.span_id},
            {"incident_id", s.incident_id},
            {"trace_id", s.trace_id},
            {"service", s.service},
            {"operation_name", s.operation_name},
            {"start_ts", s.start_ts},
            {"duration_ms", s.duration_ms},
            {"status_code", s.status_code},
            {"is_error", s.is_error},
            {"tags", s.tags},
        };
        if (s.parent_span_id) j["parent_span_id"] = *s.parent_span_id;
        if (s.error_message) j["error_message"] = *s.error_message;
        entries.push_back({{"type", "trace_span"}, {"payload", j.dump()}});
    }

    for (const auto& d : bundle.deploys) {
        nlohmann::json j{
            {"deploy_id", d.deploy_id},
            {"incident_id", d.incident_id},
            {"ts", d.ts},
            {"service", d.service},
            {"event_type", d.event_type},
            {"version", d.version},
            {"diff_summary", d.diff_summary},
            {"metadata", d.metadata},
        };
        if (d.prev_version) j["prev_version"] = *d.prev_version;
        if (d.actor) j["actor"] = *d.actor;
        if (d.commit_sha) j["commit_sha"] = *d.commit_sha;
        entries.push_back({{"type", "deploy"}, {"payload", j.dump()}});
    }

    entries.push_back({{"type", "eof"}, {"payload", "{}"}});

    // Publish in chunks of 512 to keep Redis pipeline buffers compact
    static constexpr std::size_t kChunkSize = 512;
    for (std::size_t offset = 0; offset < entries.size(); offset += kChunkSize) {
        const std::size_t end = std::min(offset + kChunkSize, entries.size());
        std::vector<std::vector<std::pair<std::string, std::string>>> chunk(
            entries.begin() + static_cast<std::ptrdiff_t>(offset),
            entries.begin() + static_cast<std::ptrdiff_t>(end));
        static_cast<void>(redis_.xadd_batch(stream_key, chunk, 10000));
    }

    return elapsed_ms(t0, Clock::now());
}

core::IngestionStats StreamIngestor::consume_and_persist(const std::string& stream_key,
                                                           const std::string& group,
                                                           const std::string& consumer) {
    const auto t_consume_start = Clock::now();
    redis_.xgroup_create_mkstream(stream_key, group, "0");

    core::Incident incident;
    bool has_incident = false;
    std::vector<core::LogRecord> logs;
    std::vector<core::MetricPoint> metrics;
    std::vector<core::TraceSpan> spans;
    std::vector<core::DeployEvent> deploys;

    bool saw_eof = false;
    int empty_polls = 0;
    while (!saw_eof && empty_polls < 3) {
        const auto batch = redis_.xreadgroup(stream_key, group, consumer, 500, 150, ">");
        if (batch.empty()) {
            ++empty_polls;
            continue;
        }
        empty_polls = 0;

        std::vector<std::string> ack_ids;
        ack_ids.reserve(batch.size());
        for (const auto& entry : batch) {
            ack_ids.push_back(entry.id);
            const auto type = entry.get_field("type").value_or("");
            const auto payload_str = entry.get_field("payload").value_or("{}");
            if (type == "eof") {
                saw_eof = true;
                continue;
            }
            const auto j = nlohmann::json::parse(payload_str);
            if (type == "incident_meta") {
                incident = incident_from_json(j);
                has_incident = true;
            } else if (type == "log") {
                core::LogRecord rec;
                rec.log_id = j.at("log_id").get<std::string>();
                rec.incident_id = j.at("incident_id").get<std::string>();
                rec.ts = j.at("ts").get<std::string>();
                rec.service = j.at("service").get<std::string>();
                rec.severity = j.at("severity").get<std::string>();
                rec.message = j.at("message").get<std::string>();
                if (j.contains("trace_id") && !j["trace_id"].is_null()) rec.trace_id = j["trace_id"].get<std::string>();
                if (j.contains("span_id") && !j["span_id"].is_null()) rec.span_id = j["span_id"].get<std::string>();
                if (j.contains("host") && !j["host"].is_null()) rec.host = j["host"].get<std::string>();
                if (j.contains("attributes")) rec.attributes = j["attributes"];
                logs.push_back(std::move(rec));
            } else if (type == "metric") {
                core::MetricPoint mp;
                mp.metric_window_id = j.at("metric_window_id").get<std::string>();
                mp.incident_id = j.at("incident_id").get<std::string>();
                mp.ts = j.at("ts").get<std::string>();
                mp.service = j.at("service").get<std::string>();
                mp.metric_name = j.at("metric_name").get<std::string>();
                mp.value = j.at("value").get<double>();
                mp.unit = j.at("unit").get<std::string>();
                mp.is_anomaly = j.at("is_anomaly").get<bool>();
                if (j.contains("labels")) mp.labels = j["labels"];
                metrics.push_back(std::move(mp));
            } else if (type == "trace_span") {
                core::TraceSpan sp;
                sp.span_id = j.at("span_id").get<std::string>();
                sp.incident_id = j.at("incident_id").get<std::string>();
                sp.trace_id = j.at("trace_id").get<std::string>();
                if (j.contains("parent_span_id") && !j["parent_span_id"].is_null()) {
                    sp.parent_span_id = j["parent_span_id"].get<std::string>();
                }
                sp.service = j.at("service").get<std::string>();
                sp.operation_name = j.at("operation_name").get<std::string>();
                sp.start_ts = j.at("start_ts").get<std::string>();
                sp.duration_ms = j.at("duration_ms").get<double>();
                sp.status_code = j.at("status_code").get<std::string>();
                sp.is_error = j.at("is_error").get<bool>();
                if (j.contains("error_message") && !j["error_message"].is_null()) {
                    sp.error_message = j["error_message"].get<std::string>();
                }
                if (j.contains("tags")) sp.tags = j["tags"];
                spans.push_back(std::move(sp));
            } else if (type == "deploy") {
                core::DeployEvent dep;
                dep.deploy_id = j.at("deploy_id").get<std::string>();
                dep.incident_id = j.at("incident_id").get<std::string>();
                dep.ts = j.at("ts").get<std::string>();
                dep.service = j.at("service").get<std::string>();
                dep.event_type = j.at("event_type").get<std::string>();
                dep.version = j.at("version").get<std::string>();
                if (j.contains("prev_version") && !j["prev_version"].is_null()) {
                    dep.prev_version = j["prev_version"].get<std::string>();
                }
                if (j.contains("actor") && !j["actor"].is_null()) {
                    dep.actor = j["actor"].get<std::string>();
                }
                if (j.contains("commit_sha") && !j["commit_sha"].is_null()) {
                    dep.commit_sha = j["commit_sha"].get<std::string>();
                }
                dep.diff_summary = j.value("diff_summary", "");
                if (j.contains("metadata")) dep.metadata = j["metadata"];
                deploys.push_back(std::move(dep));
            }
        }
        static_cast<void>(redis_.xack(stream_key, group, ack_ids));
    }

    if (!has_incident) {
        throw std::runtime_error("No incident_meta event found in stream: " + stream_key);
    }
    const auto t_consume_end = Clock::now();

    const auto t_cluster_start = Clock::now();
    const auto clusters = clusterer_.cluster(incident.incident_id, logs);
    const auto t_cluster_end = Clock::now();

    incident.status = "ready";
    incident.raw_log_count = static_cast<int>(logs.size());
    incident.dedup_cluster_count = static_cast<int>(clusters.size());

    const auto t_db_start = Clock::now();
    repo_.persist_ingested_incident(incident, clusters, logs, metrics, spans, deploys);
    const auto t_db_end = Clock::now();

    core::IngestionStats stats;
    stats.incident_id = incident.incident_id;
    stats.stream_key = stream_key;
    stats.raw_log_count = incident.raw_log_count;
    stats.cluster_count = incident.dedup_cluster_count;
    stats.compression_ratio =
        stats.cluster_count > 0
            ? static_cast<double>(stats.raw_log_count) / static_cast<double>(stats.cluster_count)
            : 0.0;
    stats.metric_count = static_cast<int>(metrics.size());
    stats.span_count = static_cast<int>(spans.size());
    stats.deploy_count = static_cast<int>(deploys.size());
    stats.consume_ms = elapsed_ms(t_consume_start, t_consume_end);
    stats.cluster_ms = elapsed_ms(t_cluster_start, t_cluster_end);
    stats.db_write_ms = elapsed_ms(t_db_start, t_db_end);
    stats.total_ms = stats.consume_ms + stats.cluster_ms + stats.db_write_ms;
    return stats;
}

core::IngestionStats StreamIngestor::ingest_bundle(const IncidentBundle& bundle,
                                                   const std::string& stream_key,
                                                   const std::string& group,
                                                   const std::string& consumer) {
    const long long pub_ms = publish_bundle(bundle, stream_key);
    auto stats = consume_and_persist(stream_key, group, consumer);
    stats.publish_ms = pub_ms;
    stats.total_ms += pub_ms;
    return stats;
}

}  // namespace rca::ingest
