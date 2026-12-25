#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "rca/db/pg_client.hpp"
#include "rca/db/rca_repo.hpp"
#include "rca/db/telemetry_repo.hpp"
#include "rca/redis/redis_client.hpp"

namespace rca::api {

struct HttpApiResponse {
    int status = 200;
    std::string status_text = "OK";
    std::string content_type = "application/json; charset=utf-8";
    std::string body;
    std::vector<std::pair<std::string, std::string>> headers;
};

struct ReplayBackend {
    std::function<nlohmann::json()> health;
    std::function<nlohmann::json(const std::optional<std::string>& source)> list_incidents;
    std::function<std::optional<nlohmann::json>(const std::string& incident_id)> get_incident_detail;
    std::function<std::optional<nlohmann::json>(const std::string& incident_id,
                                                const std::string& evidence_id)>
        get_evidence;
    std::function<std::optional<nlohmann::json>(const std::string& incident_id,
                                                const std::string& trace_id)>
        get_trace;
    std::function<std::optional<nlohmann::json>()> get_benchmark;
};

/// Pure HTTP router enforcing read-only GET/OPTIONS allow-list, strict path ID validation,
/// non-wildcard loopback CORS, and security headers.
class ReplayRouter {
public:
    explicit ReplayRouter(ReplayBackend backend);

    [[nodiscard]] HttpApiResponse handle_request(const std::string& method,
                                                 const std::string& target,
                                                 const std::string& origin = "") const;

    [[nodiscard]] static bool is_valid_id(const std::string& id);

private:
    ReplayBackend backend_;
};

/// Minimal zero-dependency POSIX-socket HTTP/1.1 server bound strictly to 127.0.0.1.
/// TODO(security): Authentication, RBAC, CSRF, and TLS are omitted because this server
/// binds exclusively to 127.0.0.1 for local single-user read-only replay demos.
class ReplayServer {
public:
    ReplayServer(db::PgClient& pg,
                 db::TelemetryRepo& telemetry_repo,
                 db::RcaRepo& rca_repo,
                 redis::RedisClient& redis,
                 std::filesystem::path benchmark_json_path = "docs/benchmark_results.json");

    /// Runs blocking accept loop on 127.0.0.1:<port> until stop_flag becomes true.
    void serve(std::uint16_t port, std::atomic<bool>& stop_flag);

private:
    ReplayRouter router_;
};

}  // namespace rca::api
