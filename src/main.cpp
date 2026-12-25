#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <csignal>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "rca/agent/investigator.hpp"
#include "rca/api/replay_server.hpp"
#include "rca/config/config.hpp"
#include "rca/db/pg_client.hpp"
#include "rca/db/rca_repo.hpp"
#include "rca/db/telemetry_repo.hpp"
#include "rca/ingest/bundle_loader.hpp"
#include "rca/ingest/stream_ingestor.hpp"
#include "rca/llm/http_client.hpp"
#include "rca/llm/llm_gateway.hpp"
#include "rca/redis/redis_client.hpp"

namespace {

void print_usage(std::string_view prog) {
    std::cout << "Usage: " << prog << " <command>\n"
              << "  --health-check                 Verify PostgreSQL 16 schema and Redis 7 connectivity\n"
              << "  --ingest <bundle_dir>          Publish bundle to Redis Streams, cluster, and persist\n"
              << "  --ingest-all <synthetic_root>  Ingest all scenario subdirectories under root\n"
              << "  --clusters <incident_id> [--limit N]  Show top anomaly clusters for an incident\n"
              << "  --list-incidents [--source SRC]       List stored incidents as JSON\n"
              << "  --investigate <incident_id>    Run bounded LLM RCA investigation and verify citations\n"
              << "  --report <incident_id>         Print stored RCA report and tool call trace\n"
              << "  --serve [--port N]             Run read-only Replay API on 127.0.0.1 (default 8080)\n"
              << "  --help                         Show this help message\n";
}

int run_health_check() {
    const auto cfg = rca::config::AppConfig::load();

    rca::db::PgClient pg(cfg.postgres);
    if (!pg.ping()) {
        spdlog::error("PostgreSQL ping failed");
        return 1;
    }
    spdlog::info("PostgreSQL ping OK ({}:{}/{})",
                 cfg.postgres.host, cfg.postgres.port, cfg.postgres.database);

    const auto schema = pg.verify_schema();
    if (!schema.all_present) {
        spdlog::error("PostgreSQL schema incomplete; missing {} table(s)",
                      schema.missing_tables.size());
        for (const auto& t : schema.missing_tables) {
            spdlog::error("  missing table: {}", t);
        }
        return 1;
    }
    spdlog::info("PostgreSQL schema OK ({}/{} core tables present)",
                 rca::db::PgClient::expected_tables().size(),
                 rca::db::PgClient::expected_tables().size());

    rca::redis::RedisClient redis(cfg.redis);
    if (!redis.ping()) {
        spdlog::error("Redis PING failed");
        return 1;
    }
    if (!redis.smoke_stream_roundtrip()) {
        spdlog::error("Redis Streams roundtrip failed");
        return 1;
    }
    spdlog::info("Redis PING + Streams OK ({}:{})", cfg.redis.host, cfg.redis.port);
    return 0;
}

nlohmann::json stats_to_json(const rca::core::IngestionStats& s) {
    return nlohmann::json{
        {"incident_id", s.incident_id},
        {"stream_key", s.stream_key},
        {"raw_log_count", s.raw_log_count},
        {"cluster_count", s.cluster_count},
        {"compression_ratio", s.compression_ratio},
        {"metric_count", s.metric_count},
        {"span_count", s.span_count},
        {"deploy_count", s.deploy_count},
        {"publish_ms", s.publish_ms},
        {"consume_ms", s.consume_ms},
        {"cluster_ms", s.cluster_ms},
        {"db_write_ms", s.db_write_ms},
        {"total_ms", s.total_ms},
    };
}

int run_ingest_one(const std::filesystem::path& bundle_dir) {
    const auto cfg = rca::config::AppConfig::load();
    rca::db::PgClient pg(cfg.postgres);
    rca::db::TelemetryRepo repo(pg);
    rca::redis::RedisClient redis(cfg.redis);
    rca::ingest::StreamIngestor ingestor(redis, repo);

    const auto bundle = rca::ingest::BundleLoader::load_directory(bundle_dir);
    const auto stream_key =
        rca::ingest::StreamIngestor::default_stream_key(bundle.incident.incident_id);
    const auto stats = ingestor.ingest_bundle(bundle, stream_key);

    std::cout << stats_to_json(stats).dump(2) << '\n';
    return 0;
}

int run_ingest_all(const std::filesystem::path& root_dir) {
    if (!std::filesystem::exists(root_dir) || !std::filesystem::is_directory(root_dir)) {
        spdlog::error("Synthetic root directory does not exist: {}", root_dir.string());
        return 1;
    }

    std::vector<std::filesystem::path> dirs;
    for (const auto& entry : std::filesystem::directory_iterator(root_dir)) {
        if (entry.is_directory() && std::filesystem::exists(entry.path() / "incident.json")) {
            dirs.push_back(entry.path());
        }
    }
    std::sort(dirs.begin(), dirs.end());

    if (dirs.empty()) {
        spdlog::error("No scenario bundles found under {}", root_dir.string());
        return 1;
    }

    const auto cfg = rca::config::AppConfig::load();
    rca::db::PgClient pg(cfg.postgres);
    rca::db::TelemetryRepo repo(pg);
    rca::redis::RedisClient redis(cfg.redis);
    rca::ingest::StreamIngestor ingestor(redis, repo);

    nlohmann::json results = nlohmann::json::array();
    for (const auto& dir : dirs) {
        const auto bundle = rca::ingest::BundleLoader::load_directory(dir);
        const auto stream_key =
            rca::ingest::StreamIngestor::default_stream_key(bundle.incident.incident_id);
        const auto stats = ingestor.ingest_bundle(bundle, stream_key);
        results.push_back(stats_to_json(stats));
    }

    std::cout << results.dump(2) << '\n';
    return 0;
}

int run_clusters(const std::string& incident_id, int limit) {
    const auto cfg = rca::config::AppConfig::load();
    rca::db::PgClient pg(cfg.postgres);
    rca::db::TelemetryRepo repo(pg);

    const auto clusters = repo.get_top_log_clusters(incident_id, limit);
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& c : clusters) {
        arr.push_back({
            {"cluster_id", c.cluster_id},
            {"service", c.service},
            {"severity", c.severity},
            {"occurrence_count", c.occurrence_count},
            {"anomaly_score", c.anomaly_score},
            {"template", c.template_str},
            {"sample_log_id", c.sample_log_id.value_or("")},
        });
    }
    std::cout << arr.dump(2) << '\n';
    return 0;
}

int run_list_incidents(const std::optional<std::string>& source) {
    if (source.has_value() && *source != "synthetic" && *source != "rcaeval_re3_ob") {
        spdlog::error("Invalid --source filter: {} (expected synthetic or rcaeval_re3_ob)",
                      *source);
        return 2;
    }
    const auto cfg = rca::config::AppConfig::load();
    rca::db::PgClient pg(cfg.postgres);
    rca::db::TelemetryRepo repo(pg);

    const auto incidents = repo.list_incidents(source);
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& inc : incidents) {
        nlohmann::json obj{
            {"incident_id", inc.incident_id},
            {"source", inc.source},
            {"scenario_name", inc.scenario_name},
            {"title", inc.title},
            {"status", inc.status},
            {"severity", inc.severity},
            {"fault_started_at", inc.fault_started_at},
            {"window_start", inc.window_start},
            {"window_end", inc.window_end},
            {"affected_services", inc.affected_services},
            {"raw_log_count", inc.raw_log_count},
            {"dedup_cluster_count", inc.dedup_cluster_count},
        };
        if (inc.ground_truth.has_value()) {
            obj["ground_truth"] = *inc.ground_truth;
        }
        arr.push_back(std::move(obj));
    }
    std::cout << arr.dump(2) << '\n';
    return 0;
}

int run_investigate(const std::string& incident_id) {
    const auto cfg = rca::config::AppConfig::load();
    rca::db::PgClient pg(cfg.postgres);
    rca::db::TelemetryRepo telemetry_repo(pg);
    rca::db::RcaRepo rca_repo(pg);
    rca::redis::RedisClient redis(cfg.redis);
    rca::llm::CurlHttpClient http;
    rca::llm::LlmGateway gateway(cfg.llm, http, &redis);
    rca::agent::Investigator investigator(telemetry_repo, rca_repo, gateway);

    const auto report = investigator.investigate(incident_id);
    const nlohmann::json j = report;
    std::cout << j.dump(2) << '\n';
    return report.verified ? 0 : 1;
}

int run_report(const std::string& incident_id) {
    const auto cfg = rca::config::AppConfig::load();
    rca::db::PgClient pg(cfg.postgres);
    rca::db::RcaRepo rca_repo(pg);

    const auto report = rca_repo.get_latest_rca_report(incident_id);
    if (!report.has_value()) {
        spdlog::error("No RCA report found for incident: {}", incident_id);
        return 1;
    }
    const auto calls = rca_repo.get_tool_calls(incident_id);
    nlohmann::json calls_json = nlohmann::json::array();
    for (const auto& tc : calls) {
        calls_json.push_back({
            {"step_index", tc.step_index},
            {"step_type", tc.step_type},
            {"tool_name", tc.tool_name},
            {"tool_args", tc.tool_args},
            {"returned_evidence_ids", tc.returned_evidence_ids},
            {"prompt_tokens", tc.prompt_tokens},
            {"completion_tokens", tc.completion_tokens},
            {"estimated_cost_usd", tc.estimated_cost_usd},
            {"latency_ms", tc.latency_ms},
            {"status", tc.status},
        });
    }

    nlohmann::json out{
        {"report", *report},
        {"tool_calls", std::move(calls_json)},
    };
    std::cout << out.dump(2) << '\n';
    return 0;
}

std::atomic<bool> g_stop_server{false};

void handle_signal(int /*sig*/) {
    g_stop_server.store(true);
}

int run_serve(std::uint16_t port) {
    const auto cfg = rca::config::AppConfig::load();
    rca::db::PgClient pg(cfg.postgres);
    rca::db::TelemetryRepo telemetry_repo(pg);
    rca::db::RcaRepo rca_repo(pg);
    rca::redis::RedisClient redis(cfg.redis);

    g_stop_server.store(false);
    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

    rca::api::ReplayServer server(pg, telemetry_repo, rca_repo, redis);
    server.serve(port, g_stop_server);
    return 0;
}

}  // namespace

int main(int argc, char* argv[]) {
    try {
        if (argc < 2) {
            print_usage(argv[0]);
            return 0;
        }
        const std::string_view arg(argv[1]);
        if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            return 0;
        }
        if (arg == "--health-check") {
            return run_health_check();
        }
        if (arg == "--ingest" && argc >= 3) {
            return run_ingest_one(argv[2]);
        }
        if (arg == "--ingest-all" && argc >= 3) {
            return run_ingest_all(argv[2]);
        }
        if (arg == "--clusters" && argc >= 3) {
            int limit = 20;
            if (argc >= 5 && std::string_view(argv[3]) == "--limit") {
                limit = std::stoi(argv[4]);
            }
            return run_clusters(argv[2], limit);
        }
        if (arg == "--list-incidents") {
            std::optional<std::string> source;
            if (argc >= 4 && std::string_view(argv[2]) == "--source") {
                source = std::string(argv[3]);
            }
            return run_list_incidents(source);
        }
        if (arg == "--investigate" && argc >= 3) {
            return run_investigate(argv[2]);
        }
        if (arg == "--report" && argc >= 3) {
            return run_report(argv[2]);
        }
        if (arg == "--serve") {
            std::uint16_t port = 8080;
            if (argc >= 4 && std::string_view(argv[2]) == "--port") {
                const int parsed = std::stoi(argv[3]);
                if (parsed < 1024 || parsed > 65535) {
                    spdlog::error("Port must be in [1024, 65535]");
                    return 2;
                }
                port = static_cast<std::uint16_t>(parsed);
            }
            return run_serve(port);
        }
        spdlog::error("Invalid arguments");
        print_usage(argv[0]);
        return 2;
    } catch (const std::exception& ex) {
        spdlog::error("Fatal error: {}", ex.what());
        return 1;
    }
}
