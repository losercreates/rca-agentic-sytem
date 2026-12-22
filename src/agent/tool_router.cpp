#include "rca/agent/tool_router.hpp"

#include <algorithm>
#include <chrono>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace rca::agent {
namespace {

std::optional<std::string> opt_nonempty_str(const nlohmann::json& args, const char* key) {
    if (!args.is_object() || !args.contains(key) || args[key].is_null()) {
        return std::nullopt;
    }
    if (!args[key].is_string()) {
        throw std::invalid_argument(std::string("Argument '") + key + "' must be a string");
    }
    auto val = args[key].get<std::string>();
    if (val.empty()) {
        return std::nullopt;
    }
    return val;
}

int opt_int(const nlohmann::json& args, const char* key, int default_val) {
    if (!args.is_object() || !args.contains(key) || args[key].is_null()) {
        return default_val;
    }
    if (!args[key].is_number_integer()) {
        throw std::invalid_argument(std::string("Argument '") + key + "' must be an integer");
    }
    return args[key].get<int>();
}

bool opt_bool(const nlohmann::json& args, const char* key, bool default_val) {
    if (!args.is_object() || !args.contains(key) || args[key].is_null()) {
        return default_val;
    }
    if (!args[key].is_boolean()) {
        throw std::invalid_argument(std::string("Argument '") + key + "' must be a boolean");
    }
    return args[key].get<bool>();
}

void push_unique(std::vector<std::string>& out,
                 std::unordered_set<std::string>& seen,
                 const std::string& id) {
    if (!id.empty() && seen.insert(id).second) {
        out.push_back(id);
    }
}

std::string truncate_msg(std::string s, std::size_t max_len = 500) {
    if (s.size() > max_len) {
        s.resize(max_len);
        s += "...";
    }
    return s;
}

}  // namespace

ToolRouter::ToolRouter(db::TelemetryRepo& repo) : repo_(repo) {}

const nlohmann::json& ToolRouter::tool_schemas() {
    static const nlohmann::json schemas = nlohmann::json::array({
        {
            {"type", "function"},
            {"function", {
                {"name", "search_logs"},
                {"description", "Search raw incident logs in PostgreSQL. Returns records with explicit citable log_id values."},
                {"parameters", {
                    {"type", "object"},
                    {"properties", {
                        {"service", {{"type", "string"}, {"description", "Optional service name filter"}}},
                        {"severity", {{"type", "string"}, {"enum", {"TRACE", "DEBUG", "INFO", "WARN", "ERROR", "FATAL"}}}},
                        {"query", {{"type", "string"}, {"description", "Optional case-insensitive substring match against log message"}}},
                        {"start_ts", {{"type", "string"}, {"description", "Optional ISO-8601 UTC start timestamp"}}},
                        {"end_ts", {{"type", "string"}, {"description", "Optional ISO-8601 UTC end timestamp"}}},
                        {"limit", {{"type", "integer"}, {"description", "Max logs to return (1..25, default 15)"}}}
                    }},
                    {"additionalProperties", false}
                }}
            }}
        },
        {
            {"type", "function"},
            {"function", {
                {"name", "query_metrics"},
                {"description", "Query 1-minute aggregated metric windows for an incident. Returns summaries with explicit citable metric_window_id values."},
                {"parameters", {
                    {"type", "object"},
                    {"properties", {
                        {"service", {{"type", "string"}, {"description", "Optional service name filter"}}},
                        {"metric_name", {{"type", "string"}, {"description", "Optional metric name filter"}}},
                        {"start_ts", {{"type", "string"}, {"description", "Optional ISO-8601 UTC start timestamp"}}},
                        {"end_ts", {{"type", "string"}, {"description", "Optional ISO-8601 UTC end timestamp"}}},
                        {"only_anomalies", {{"type", "boolean"}, {"description", "If true, return only anomalous metric windows"}}}
                    }},
                    {"additionalProperties", false}
                }}
            }}
        },
        {
            {"type", "function"},
            {"function", {
                {"name", "list_error_traces"},
                {"description", "List distributed traces that contain error spans. Returns trace_ids and critical citable span_ids."},
                {"parameters", {
                    {"type", "object"},
                    {"properties", {
                        {"service", {{"type", "string"}, {"description", "Optional service name participating in the trace"}}},
                        {"start_ts", {{"type", "string"}, {"description", "Optional ISO-8601 UTC start timestamp"}}},
                        {"end_ts", {{"type", "string"}, {"description", "Optional ISO-8601 UTC end timestamp"}}},
                        {"limit", {{"type", "integer"}, {"description", "Max traces to return (1..15, default 10)"}}}
                    }},
                    {"additionalProperties", false}
                }}
            }}
        },
        {
            {"type", "function"},
            {"function", {
                {"name", "get_trace"},
                {"description", "Inspect all ordered parent/child spans for a specific trace_id. Returns spans with explicit citable span_id values."},
                {"parameters", {
                    {"type", "object"},
                    {"properties", {
                        {"trace_id", {{"type", "string"}, {"description", "Exact trace_id to inspect"}}}
                    }},
                    {"required", {"trace_id"}},
                    {"additionalProperties", false}
                }}
            }}
        },
        {
            {"type", "function"},
            {"function", {
                {"name", "get_recent_deploys"},
                {"description", "List recent deploys, releases, or config changes before/around the incident. Returns events with explicit citable deploy_id values."},
                {"parameters", {
                    {"type", "object"},
                    {"properties", {
                        {"service", {{"type", "string"}, {"description", "Optional service name filter"}}},
                        {"window_minutes", {{"type", "integer"}, {"description", "Lookback window in minutes (1..1440, default 60)"}}}
                    }},
                    {"additionalProperties", false}
                }}
            }}
        }
    });
    return schemas;
}

ToolExecutionResult ToolRouter::execute(const std::string& incident_id,
                                        const std::string& default_anchor_ts,
                                        const std::string& tool_name,
                                        const nlohmann::json& args) {
    const auto t0 = std::chrono::steady_clock::now();
    ToolExecutionResult res;
    std::unordered_set<std::string> seen_ids;

    try {
        if (!args.is_object() && !args.is_null()) {
            throw std::invalid_argument("Tool arguments must be a JSON object");
        }

        if (tool_name == "search_logs") {
            core::LogSearchQuery q;
            q.incident_id = incident_id;
            q.service = opt_nonempty_str(args, "service");
            q.severity = opt_nonempty_str(args, "severity");
            q.query = opt_nonempty_str(args, "query");
            q.start_ts = opt_nonempty_str(args, "start_ts");
            q.end_ts = opt_nonempty_str(args, "end_ts");
            q.limit = std::max(1, std::min(opt_int(args, "limit", 15), 25));

            const auto logs = repo_.search_logs(q);
            nlohmann::json rows = nlohmann::json::array();
            for (const auto& l : logs) {
                push_unique(res.returned_evidence_ids, seen_ids, l.log_id);
                nlohmann::json row{
                    {"log_id", l.log_id},
                    {"ts", l.ts},
                    {"service", l.service},
                    {"severity", l.severity},
                    {"message", truncate_msg(l.message)},
                };
                if (l.trace_id) row["trace_id"] = *l.trace_id;
                if (l.span_id) row["span_id"] = *l.span_id;
                rows.push_back(std::move(row));
            }
            res.result_json = {{"count", rows.size()}, {"logs", std::move(rows)}};
        } else if (tool_name == "query_metrics") {
            core::MetricQuery q;
            q.incident_id = incident_id;
            q.service = opt_nonempty_str(args, "service");
            q.metric_name = opt_nonempty_str(args, "metric_name");
            q.start_ts = opt_nonempty_str(args, "start_ts");
            q.end_ts = opt_nonempty_str(args, "end_ts");
            q.only_anomalies = opt_bool(args, "only_anomalies", false);

            auto windows = repo_.query_metrics(q);
            if (windows.size() > 12) {
                windows.resize(12);
            }
            nlohmann::json rows = nlohmann::json::array();
            for (const auto& w : windows) {
                push_unique(res.returned_evidence_ids, seen_ids, w.metric_window_id);
                rows.push_back({
                    {"metric_window_id", w.metric_window_id},
                    {"service", w.service},
                    {"metric_name", w.metric_name},
                    {"unit", w.unit},
                    {"window_start", w.window_start},
                    {"window_end", w.window_end},
                    {"min", w.min_val},
                    {"max", w.max_val},
                    {"avg", w.avg_val},
                    {"p95", w.p95_val},
                    {"sample_count", w.sample_count},
                    {"any_anomaly", w.any_anomaly},
                });
            }
            res.result_json = {{"count", rows.size()}, {"metric_windows", std::move(rows)}};
        } else if (tool_name == "list_error_traces") {
            core::TraceSearchQuery q;
            q.incident_id = incident_id;
            q.service = opt_nonempty_str(args, "service");
            q.start_ts = opt_nonempty_str(args, "start_ts");
            q.end_ts = opt_nonempty_str(args, "end_ts");
            q.limit = std::max(1, std::min(opt_int(args, "limit", 10), 15));

            const auto traces = repo_.list_error_traces(q);
            nlohmann::json rows = nlohmann::json::array();
            for (const auto& t : traces) {
                for (const auto& sid : t.error_span_ids) {
                    push_unique(res.returned_evidence_ids, seen_ids, sid);
                }
                rows.push_back({
                    {"trace_id", t.trace_id},
                    {"root_service", t.root_service},
                    {"root_operation", t.root_operation},
                    {"start_ts", t.start_ts},
                    {"total_duration_ms", t.total_duration_ms},
                    {"span_count", t.span_count},
                    {"error_span_count", t.error_span_count},
                    {"error_span_ids", t.error_span_ids},
                });
            }
            res.result_json = {{"count", rows.size()}, {"traces", std::move(rows)}};
        } else if (tool_name == "get_trace") {
            const auto trace_id = opt_nonempty_str(args, "trace_id");
            if (!trace_id.has_value()) {
                throw std::invalid_argument("get_trace requires non-empty 'trace_id'");
            }
            const auto spans = repo_.get_trace(incident_id, *trace_id);
            nlohmann::json rows = nlohmann::json::array();
            for (const auto& s : spans) {
                push_unique(res.returned_evidence_ids, seen_ids, s.span_id);
                nlohmann::json row{
                    {"span_id", s.span_id},
                    {"trace_id", s.trace_id},
                    {"service", s.service},
                    {"operation_name", s.operation_name},
                    {"start_ts", s.start_ts},
                    {"duration_ms", s.duration_ms},
                    {"status_code", s.status_code},
                    {"is_error", s.is_error},
                };
                if (s.parent_span_id) row["parent_span_id"] = *s.parent_span_id;
                if (s.error_message) row["error_message"] = *s.error_message;
                rows.push_back(std::move(row));
            }
            res.result_json = {{"count", rows.size()}, {"spans", std::move(rows)}};
        } else if (tool_name == "get_recent_deploys") {
            core::DeployQuery q;
            q.incident_id = incident_id;
            q.service = opt_nonempty_str(args, "service");
            if (!default_anchor_ts.empty()) {
                q.anchor_ts = default_anchor_ts;
            }
            q.window_minutes = std::max(1, std::min(opt_int(args, "window_minutes", 60), 1440));

            const auto deploys = repo_.get_recent_deploys(q);
            nlohmann::json rows = nlohmann::json::array();
            for (const auto& d : deploys) {
                push_unique(res.returned_evidence_ids, seen_ids, d.deploy_id);
                nlohmann::json row{
                    {"deploy_id", d.deploy_id},
                    {"ts", d.ts},
                    {"service", d.service},
                    {"event_type", d.event_type},
                    {"version", d.version},
                    {"diff_summary", d.diff_summary},
                };
                if (d.prev_version) row["prev_version"] = *d.prev_version;
                if (d.actor) row["actor"] = *d.actor;
                rows.push_back(std::move(row));
            }
            res.result_json = {{"count", rows.size()}, {"deploys", std::move(rows)}};
        } else {
            res.ok = false;
            res.error_message = "Unknown or unauthorized read-only tool: " + tool_name;
            res.result_json = {{"error", res.error_message}};
        }
    } catch (const std::exception& ex) {
        res.ok = false;
        res.error_message = ex.what();
        res.result_json = {{"error", res.error_message}};
    }

    const auto t1 = std::chrono::steady_clock::now();
    res.latency_ms =
        static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count());
    return res;
}

}  // namespace rca::agent
