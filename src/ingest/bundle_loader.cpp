#include "rca/ingest/bundle_loader.hpp"

#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace rca::ingest {
namespace {

std::filesystem::path resolve_child_file(const std::filesystem::path& base_canonical,
                                           const std::string& filename,
                                           bool required) {
    const auto candidate = std::filesystem::weakly_canonical(base_canonical / filename);
    const std::string base_str = base_canonical.string() + "/";
    const std::string cand_str = candidate.string();
    if (cand_str.rfind(base_str, 0) != 0) {
        throw std::runtime_error("Path traversal rejected for file: " + filename);
    }
    if (!std::filesystem::exists(candidate)) {
        if (required) {
            throw std::runtime_error("Missing required bundle file: " + cand_str);
        }
        return {};
    }
    if (!std::filesystem::is_regular_file(candidate)) {
        throw std::runtime_error("Bundle entry is not a regular file: " + cand_str);
    }
    if (std::filesystem::file_size(candidate) > BundleLoader::kMaxFileBytes) {
        throw std::runtime_error("Bundle file exceeds 64MB limit: " + cand_str);
    }
    return candidate;
}

std::string trim_cr(std::string line) {
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }
    return line;
}

std::vector<std::string> split_csv_line(const std::string& line) {
    std::vector<std::string> cols;
    std::string cur;
    bool in_quotes = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (c == '"') {
            if (in_quotes && i + 1 < line.size() && line[i + 1] == '"') {
                cur.push_back('"');
                ++i;
            } else {
                in_quotes = !in_quotes;
            }
        } else if (c == ',' && !in_quotes) {
            cols.push_back(std::move(cur));
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    cols.push_back(std::move(cur));
    return cols;
}

std::optional<std::string> opt_json_str(const nlohmann::json& j, const char* key) {
    if (!j.contains(key) || j.at(key).is_null()) {
        return std::nullopt;
    }
    return j.at(key).get<std::string>();
}

}  // namespace

IncidentBundle BundleLoader::load_directory(const std::filesystem::path& bundle_dir) {
    if (!std::filesystem::exists(bundle_dir) || !std::filesystem::is_directory(bundle_dir)) {
        throw std::runtime_error("Bundle directory does not exist: " + bundle_dir.string());
    }
    const auto base = std::filesystem::weakly_canonical(bundle_dir);

    const auto inc_path = resolve_child_file(base, "incident.json", true);
    const auto logs_path = resolve_child_file(base, "logs.jsonl", true);
    const auto metrics_path = resolve_child_file(base, "metrics.csv", true);
    const auto traces_path = resolve_child_file(base, "traces.jsonl", true);
    const auto deploys_path = resolve_child_file(base, "deploys.jsonl", true);
    const auto gt_path = resolve_child_file(base, "ground_truth.json", false);

    IncidentBundle bundle;

    // 1. incident.json
    {
        std::ifstream in(inc_path);
        const auto j = nlohmann::json::parse(in);
        bundle.incident.incident_id = j.at("incident_id").get<std::string>();
        bundle.incident.source = j.value("source", "synthetic");
        bundle.incident.scenario_name = j.at("scenario_name").get<std::string>();
        bundle.incident.title = j.at("title").get<std::string>();
        bundle.incident.severity = j.value("severity", "SEV1");
        bundle.incident.fault_started_at = j.at("fault_started_at").get<std::string>();
        bundle.incident.window_start = j.at("window_start").get<std::string>();
        bundle.incident.window_end = j.at("window_end").get<std::string>();
        if (j.contains("affected_services")) {
            bundle.incident.affected_services =
                j.at("affected_services").get<std::vector<std::string>>();
        }
        bundle.incident.raw_log_count = j.value("raw_log_count", 0);
    }

    // 2. optional ground_truth.json
    if (!gt_path.empty()) {
        std::ifstream in(gt_path);
        bundle.incident.ground_truth = nlohmann::json::parse(in);
    }

    // 3. logs.jsonl
    {
        std::ifstream in(logs_path);
        std::string line;
        while (std::getline(in, line)) {
            line = trim_cr(std::move(line));
            if (line.empty()) continue;
            const auto j = nlohmann::json::parse(line);
            core::LogRecord rec;
            rec.log_id = j.at("log_id").get<std::string>();
            rec.incident_id = j.value("incident_id", bundle.incident.incident_id);
            rec.ts = j.at("ts").get<std::string>();
            rec.service = j.at("service").get<std::string>();
            rec.severity = j.at("severity").get<std::string>();
            rec.trace_id = opt_json_str(j, "trace_id");
            rec.span_id = opt_json_str(j, "span_id");
            rec.host = opt_json_str(j, "host");
            rec.message = j.at("message").get<std::string>();
            if (j.contains("attributes") && j.at("attributes").is_object()) {
                rec.attributes = j.at("attributes");
            }
            bundle.logs.push_back(std::move(rec));
        }
    }

    // 4. metrics.csv
    {
        std::ifstream in(metrics_path);
        std::string header_line;
        if (!std::getline(in, header_line)) {
            throw std::runtime_error("Empty metrics.csv: " + metrics_path.string());
        }
        std::string line;
        while (std::getline(in, line)) {
            line = trim_cr(std::move(line));
            if (line.empty()) continue;
            const auto cols = split_csv_line(line);
            if (cols.size() < 7) {
                throw std::runtime_error("Malformed metrics.csv row (expected 7 columns)");
            }
            core::MetricPoint mp;
            mp.incident_id = bundle.incident.incident_id;
            mp.ts = cols[0];
            mp.service = cols[1];
            mp.metric_name = cols[2];
            mp.value = std::stod(cols[3]);
            mp.unit = cols[4];
            mp.is_anomaly = (cols[5] == "true" || cols[5] == "True" || cols[5] == "1");
            mp.metric_window_id = cols[6];
            bundle.metrics.push_back(std::move(mp));
        }
    }

    // 5. traces.jsonl
    {
        std::ifstream in(traces_path);
        std::string line;
        while (std::getline(in, line)) {
            line = trim_cr(std::move(line));
            if (line.empty()) continue;
            const auto j = nlohmann::json::parse(line);
            core::TraceSpan sp;
            sp.span_id = j.at("span_id").get<std::string>();
            sp.incident_id = j.value("incident_id", bundle.incident.incident_id);
            sp.trace_id = j.at("trace_id").get<std::string>();
            sp.parent_span_id = opt_json_str(j, "parent_span_id");
            sp.service = j.at("service").get<std::string>();
            sp.operation_name = j.at("operation_name").get<std::string>();
            sp.start_ts = j.at("start_ts").get<std::string>();
            sp.duration_ms = j.at("duration_ms").get<double>();
            sp.status_code = j.value("status_code", "OK");
            sp.is_error = j.value("is_error", false);
            sp.error_message = opt_json_str(j, "error_message");
            if (j.contains("tags") && j.at("tags").is_object()) {
                sp.tags = j.at("tags");
            }
            bundle.spans.push_back(std::move(sp));
        }
    }

    // 6. deploys.jsonl
    {
        std::ifstream in(deploys_path);
        std::string line;
        while (std::getline(in, line)) {
            line = trim_cr(std::move(line));
            if (line.empty()) continue;
            const auto j = nlohmann::json::parse(line);
            core::DeployEvent dep;
            dep.deploy_id = j.at("deploy_id").get<std::string>();
            dep.incident_id = j.value("incident_id", bundle.incident.incident_id);
            dep.ts = j.at("ts").get<std::string>();
            dep.service = j.at("service").get<std::string>();
            dep.event_type = j.value("event_type", "release");
            dep.version = j.at("version").get<std::string>();
            dep.prev_version = opt_json_str(j, "prev_version");
            dep.actor = opt_json_str(j, "actor");
            dep.commit_sha = opt_json_str(j, "commit_sha");
            dep.diff_summary = j.value("diff_summary", "");
            if (j.contains("metadata") && j.at("metadata").is_object()) {
                dep.metadata = j.at("metadata");
            }
            bundle.deploys.push_back(std::move(dep));
        }
    }

    return bundle;
}

}  // namespace rca::ingest
