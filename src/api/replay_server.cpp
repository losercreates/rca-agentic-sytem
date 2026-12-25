#include "rca/api/replay_server.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <spdlog/spdlog.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace rca::api {
namespace {

constexpr std::size_t kMaxRequestBytes = 8192;

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

bool is_allowed_origin(const std::string& origin) {
    return origin == "http://127.0.0.1:5173" || origin == "http://localhost:5173";
}

void attach_security_headers(HttpApiResponse& resp, const std::string& origin) {
    resp.headers.emplace_back("X-Content-Type-Options", "nosniff");
    resp.headers.emplace_back("X-Frame-Options", "DENY");
    resp.headers.emplace_back("Cache-Control", "no-store");
    resp.headers.emplace_back("Content-Security-Policy", "default-src 'none'; frame-ancestors 'none'");
    resp.headers.emplace_back("Referrer-Policy", "no-referrer");
    resp.headers.emplace_back("Permissions-Policy", "camera=(), microphone=(), geolocation=()");
    resp.headers.emplace_back("Connection", "close");
    if (!origin.empty() && is_allowed_origin(origin)) {
        resp.headers.emplace_back("Access-Control-Allow-Origin", origin);
        resp.headers.emplace_back("Vary", "Origin");
        resp.headers.emplace_back("Access-Control-Allow-Methods", "GET, OPTIONS");
        resp.headers.emplace_back("Access-Control-Allow-Headers", "Content-Type");
    }
}

HttpApiResponse json_error(int status,
                           const std::string& status_text,
                           const std::string& message,
                           const std::string& origin) {
    HttpApiResponse resp;
    resp.status = status;
    resp.status_text = status_text;
    resp.body = nlohmann::json{{"error", message}}.dump();
    attach_security_headers(resp, origin);
    return resp;
}

HttpApiResponse json_ok(const nlohmann::json& payload, const std::string& origin) {
    HttpApiResponse resp;
    resp.status = 200;
    resp.status_text = "OK";
    resp.body = payload.dump();
    attach_security_headers(resp, origin);
    return resp;
}

std::vector<std::string> split_path(std::string_view path) {
    std::vector<std::string> parts;
    std::size_t i = 0;
    while (i < path.size()) {
        while (i < path.size() && path[i] == '/') ++i;
        if (i >= path.size()) break;
        std::size_t j = i;
        while (j < path.size() && path[j] != '/') ++j;
        parts.emplace_back(path.substr(i, j - i));
        i = j;
    }
    return parts;
}

std::optional<std::string> get_query_param(std::string_view query, std::string_view key) {
    std::size_t i = 0;
    while (i < query.size()) {
        auto amp = query.find('&', i);
        if (amp == std::string_view::npos) amp = query.size();
        const auto pair = query.substr(i, amp - i);
        const auto eq = pair.find('=');
        if (eq != std::string_view::npos && pair.substr(0, eq) == key) {
            return std::string(pair.substr(eq + 1));
        }
        i = amp + 1;
    }
    return std::nullopt;
}

std::string serialize_http(const HttpApiResponse& resp) {
    std::ostringstream oss;
    oss << "HTTP/1.1 " << resp.status << ' ' << resp.status_text << "\r\n";
    if (!resp.content_type.empty() && !resp.body.empty()) {
        oss << "Content-Type: " << resp.content_type << "\r\n";
    }
    oss << "Content-Length: " << resp.body.size() << "\r\n";
    for (const auto& [k, v] : resp.headers) {
        oss << k << ": " << v << "\r\n";
    }
    oss << "\r\n" << resp.body;
    return oss.str();
}

void send_all(int fd, const std::string& data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        const ssize_t n = send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
        if (n <= 0) break;
        sent += static_cast<std::size_t>(n);
    }
}

std::string normalize_svc(std::string s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '_') out.push_back('-');
        else out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

nlohmann::json build_incident_json(const core::Incident& inc,
                                   const std::optional<core::RcaReport>& rep) {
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
        {"compression_ratio", inc.dedup_cluster_count > 0
                                  ? static_cast<double>(inc.raw_log_count) /
                                        static_cast<double>(inc.dedup_cluster_count)
                                  : 0.0},
    };
    if (inc.ground_truth.has_value()) {
        obj["ground_truth"] = *inc.ground_truth;
    }
    if (rep.has_value()) {
        std::string gt_svc;
        std::string fault_type;
        if (inc.ground_truth.has_value()) {
            gt_svc = inc.ground_truth->value("root_cause_service", "");
            fault_type = inc.ground_truth->value(
                "fault_type", inc.ground_truth->value("fault_code", ""));
        }
        const bool top1_hit =
            !gt_svc.empty() && normalize_svc(gt_svc) == normalize_svc(rep->root_cause_service);
        obj["summary"] = {
            {"has_report", true},
            {"predicted_service", rep->root_cause_service},
            {"ground_truth_service", gt_svc},
            {"fault_type", fault_type},
            {"top1_hit", top1_hit},
            {"verified", rep->verified},
            {"citation_precision", rep->citation_precision},
            {"retry_count", rep->retry_count},
            {"total_tool_calls", rep->total_tool_calls},
            {"total_cost_usd", rep->total_cost_usd},
            {"total_latency_ms", rep->total_latency_ms},
        };
    } else {
        obj["summary"] = {{"has_report", false}};
    }
    return obj;
}

}  // namespace

ReplayRouter::ReplayRouter(ReplayBackend backend) : backend_(std::move(backend)) {}

bool ReplayRouter::is_valid_id(const std::string& id) {
    if (id.empty() || id.size() > 128) {
        return false;
    }
    if (id.find("..") != std::string::npos) {
        return false;
    }
    for (char c : id) {
        const bool ok = std::isalnum(static_cast<unsigned char>(c)) != 0 ||
                        c == '_' || c == '-' || c == '.';
        if (!ok) {
            return false;
        }
    }
    return true;
}

HttpApiResponse ReplayRouter::handle_request(const std::string& method,
                                             const std::string& target,
                                             const std::string& origin) const {
    if (method == "OPTIONS") {
        HttpApiResponse resp;
        resp.status = 204;
        resp.status_text = "No Content";
        attach_security_headers(resp, origin);
        return resp;
    }
    if (method != "GET") {
        auto resp = json_error(405, "Method Not Allowed", "Only GET and OPTIONS are allowed", origin);
        resp.headers.emplace_back("Allow", "GET, OPTIONS");
        return resp;
    }

    if (target.find("..") != std::string::npos || target.find("%2e") != std::string::npos ||
        target.find("%2E") != std::string::npos || target.find('\\') != std::string::npos) {
        return json_error(400, "Bad Request", "Invalid path", origin);
    }

    std::string_view path = target;
    std::string_view query;
    const auto qpos = target.find('?');
    if (qpos != std::string_view::npos) {
        path = std::string_view(target).substr(0, qpos);
        query = std::string_view(target).substr(qpos + 1);
    }

    const auto parts = split_path(path);
    if (parts.size() == 2 && parts[0] == "api" && parts[1] == "health") {
        return json_ok(backend_.health(), origin);
    }
    if (parts.size() == 2 && parts[0] == "api" && parts[1] == "benchmark") {
        const auto bm = backend_.get_benchmark();
        if (!bm.has_value()) {
            return json_error(404, "Not Found", "Benchmark results file not found", origin);
        }
        return json_ok(*bm, origin);
    }
    if (parts.size() == 2 && parts[0] == "api" && parts[1] == "incidents") {
        const auto src = get_query_param(query, "source");
        if (src.has_value() && *src != "synthetic" && *src != "rcaeval_re3_ob") {
            return json_error(400, "Bad Request", "Invalid source filter", origin);
        }
        return json_ok(backend_.list_incidents(src), origin);
    }
    if (parts.size() == 3 && parts[0] == "api" && parts[1] == "incidents") {
        if (!is_valid_id(parts[2])) {
            return json_error(400, "Bad Request", "Invalid incident_id", origin);
        }
        const auto detail = backend_.get_incident_detail(parts[2]);
        if (!detail.has_value()) {
            return json_error(404, "Not Found", "Incident not found", origin);
        }
        return json_ok(*detail, origin);
    }
    if (parts.size() == 5 && parts[0] == "api" && parts[1] == "incidents" &&
        parts[3] == "evidence") {
        if (!is_valid_id(parts[2]) || !is_valid_id(parts[4])) {
            return json_error(400, "Bad Request", "Invalid incident_id or evidence_id", origin);
        }
        const auto ev = backend_.get_evidence(parts[2], parts[4]);
        if (!ev.has_value()) {
            return json_error(404, "Not Found", "Evidence record not found", origin);
        }
        return json_ok(*ev, origin);
    }
    if (parts.size() == 5 && parts[0] == "api" && parts[1] == "incidents" &&
        parts[3] == "traces") {
        if (!is_valid_id(parts[2]) || !is_valid_id(parts[4])) {
            return json_error(400, "Bad Request", "Invalid incident_id or trace_id", origin);
        }
        const auto tr = backend_.get_trace(parts[2], parts[4]);
        if (!tr.has_value()) {
            return json_error(404, "Not Found", "Trace not found", origin);
        }
        return json_ok(*tr, origin);
    }

    return json_error(404, "Not Found", "Endpoint not found", origin);
}

ReplayServer::ReplayServer(db::PgClient& pg,
                           db::TelemetryRepo& telemetry_repo,
                           db::RcaRepo& rca_repo,
                           redis::RedisClient& redis,
                           std::filesystem::path benchmark_json_path)
    : router_(ReplayBackend{
          [&pg, &redis]() -> nlohmann::json {
              bool pg_ok = false;
              bool rd_ok = false;
              try {
                  pg_ok = pg.ping();
              } catch (...) {
              }
              try {
                  rd_ok = redis.ping();
              } catch (...) {
              }
              return {{"status", (pg_ok && rd_ok) ? "ok" : "degraded"},
                      {"postgres", pg_ok},
                      {"redis", rd_ok}};
          },
          [&telemetry_repo, &rca_repo](const std::optional<std::string>& source) -> nlohmann::json {
              const auto incidents = telemetry_repo.list_incidents(source);
              nlohmann::json arr = nlohmann::json::array();
              for (const auto& inc : incidents) {
                  const auto rep = rca_repo.get_latest_rca_report(inc.incident_id);
                  arr.push_back(build_incident_json(inc, rep));
              }
              return arr;
          },
          [&telemetry_repo, &rca_repo](const std::string& incident_id) -> std::optional<nlohmann::json> {
              const auto inc = telemetry_repo.get_incident(incident_id);
              if (!inc.has_value()) return std::nullopt;
              const auto clusters = telemetry_repo.get_top_log_clusters(incident_id, 50);
              const auto metrics = telemetry_repo.get_incident_anomaly_metrics(incident_id, 24);
              const auto rep = rca_repo.get_latest_rca_report(incident_id);
              const auto calls = rca_repo.get_tool_calls(incident_id);

              nlohmann::json clusters_json = nlohmann::json::array();
              for (const auto& c : clusters) {
                  clusters_json.push_back({
                      {"cluster_id", c.cluster_id},
                      {"service", c.service},
                      {"severity", c.severity},
                      {"occurrence_count", c.occurrence_count},
                      {"first_seen", c.first_seen},
                      {"last_seen", c.last_seen},
                      {"anomaly_score", c.anomaly_score},
                      {"template", c.template_str},
                      {"sample_log_id", c.sample_log_id.value_or("")},
                  });
              }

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
                      {"error_message", tc.error_message.value_or("")},
                  });
              }

              nlohmann::json out{
                  {"incident", build_incident_json(*inc, rep)},
                  {"clusters", std::move(clusters_json)},
                  {"anomaly_metrics", metrics},
                  {"tool_calls", std::move(calls_json)},
              };
              if (rep.has_value()) {
                  out["report"] = *rep;
              } else {
                  out["report"] = nullptr;
              }
              return out;
          },
          [&telemetry_repo](const std::string& incident_id,
                            const std::string& evidence_id) -> std::optional<nlohmann::json> {
              return telemetry_repo.get_evidence_by_id(incident_id, evidence_id);
          },
          [&telemetry_repo](const std::string& incident_id,
                            const std::string& trace_id) -> std::optional<nlohmann::json> {
              const auto spans = telemetry_repo.get_trace(incident_id, trace_id);
              if (spans.empty()) return std::nullopt;
              nlohmann::json arr = nlohmann::json::array();
              for (const auto& s : spans) {
                  arr.push_back({
                      {"span_id", s.span_id},
                      {"trace_id", s.trace_id},
                      {"parent_span_id", s.parent_span_id.value_or("")},
                      {"service", s.service},
                      {"operation_name", s.operation_name},
                      {"start_ts", s.start_ts},
                      {"duration_ms", s.duration_ms},
                      {"status_code", s.status_code},
                      {"is_error", s.is_error},
                      {"error_message", s.error_message.value_or("")},
                  });
              }
              return nlohmann::json{{"trace_id", trace_id}, {"spans", std::move(arr)}};
          },
          [benchmark_json_path = std::move(benchmark_json_path)]() -> std::optional<nlohmann::json> {
              if (!std::filesystem::exists(benchmark_json_path) ||
                  !std::filesystem::is_regular_file(benchmark_json_path)) {
                  return std::nullopt;
              }
              std::ifstream in(benchmark_json_path);
              return nlohmann::json::parse(in);
          },
      }) {}

void ReplayServer::serve(std::uint16_t port, std::atomic<bool>& stop_flag) {
    if (port < 1024) {
        throw std::invalid_argument("Replay server port must be in [1024, 65535]");
    }

    const int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) {
        throw std::runtime_error("socket() failed");
    }

    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    // Accept timeout lets accept loop check stop_flag cleanly without busy waiting.
    timeval accept_tv{};
    accept_tv.tv_sec = 1;
    accept_tv.tv_usec = 0;
    setsockopt(server_fd, SOL_SOCKET, SO_RCVTIMEO, &accept_tv, sizeof(accept_tv));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    // Strictly bind to loopback 127.0.0.1 (never 0.0.0.0).
    if (inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr) != 1) {
        close(server_fd);
        throw std::runtime_error("inet_pton(127.0.0.1) failed");
    }

    if (bind(server_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        close(server_fd);
        throw std::runtime_error("bind(127.0.0.1:" + std::to_string(port) + ") failed");
    }
    if (listen(server_fd, 32) < 0) {
        close(server_fd);
        throw std::runtime_error("listen() failed");
    }

    spdlog::info("Replay API listening on http://127.0.0.1:{} (read-only GET/OPTIONS)", port);

    while (!stop_flag.load()) {
        sockaddr_in client_addr{};
        socklen_t client_len = sizeof(client_addr);
        const int client_fd =
            accept(server_fd, reinterpret_cast<sockaddr*>(&client_addr), &client_len);
        if (client_fd < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
                continue;
            }
            spdlog::warn("accept() error: {}", std::strerror(errno));
            continue;
        }

        timeval io_tv{};
        io_tv.tv_sec = 5;
        io_tv.tv_usec = 0;
        setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &io_tv, sizeof(io_tv));
        setsockopt(client_fd, SOL_SOCKET, SO_SNDTIMEO, &io_tv, sizeof(io_tv));

        std::string req_buf;
        req_buf.reserve(1024);
        char chunk[2048];
        bool header_complete = false;
        while (req_buf.size() < kMaxRequestBytes) {
            const ssize_t n = recv(client_fd, chunk, sizeof(chunk), 0);
            if (n <= 0) break;
            req_buf.append(chunk, static_cast<std::size_t>(n));
            if (req_buf.find("\r\n\r\n") != std::string::npos) {
                header_complete = true;
                break;
            }
        }

        HttpApiResponse resp;
        if (!header_complete) {
            resp = json_error(400, "Bad Request", "Incomplete or oversized HTTP request", "");
        } else {
            try {
                std::istringstream iss(req_buf);
                std::string method, target, version;
                iss >> method >> target >> version;
                std::string origin;
                std::string line;
                std::getline(iss, line);
                while (std::getline(iss, line)) {
                    if (line == "\r" || line.empty()) break;
                    const auto colon = line.find(':');
                    if (colon != std::string::npos &&
                        to_lower_ascii(line.substr(0, colon)) == "origin") {
                        auto val = line.substr(colon + 1);
                        while (!val.empty() && (val.front() == ' ' || val.front() == '\t')) {
                            val.erase(val.begin());
                        }
                        while (!val.empty() && (val.back() == '\r' || val.back() == ' ')) {
                            val.pop_back();
                        }
                        origin = std::move(val);
                    }
                }
                resp = router_.handle_request(method, target, origin);
            } catch (const std::exception&) {
                // Never expose internal SQL or exception details to HTTP clients.
                resp = json_error(500, "Internal Server Error", "Internal server error", "");
            }
        }

        send_all(client_fd, serialize_http(resp));
        close(client_fd);
    }

    close(server_fd);
    spdlog::info("Replay API stopped cleanly");
}

}  // namespace rca::api
