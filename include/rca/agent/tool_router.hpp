#pragma once

#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "rca/db/telemetry_repo.hpp"

namespace rca::agent {

struct ToolExecutionResult {
    bool ok = true;
    nlohmann::json result_json = nlohmann::json::object();
    std::vector<std::string> returned_evidence_ids;
    int latency_ms = 0;
    std::string error_message;
};

/// Exposes OpenAI function-calling schemas and dispatches strict read-only tools to TelemetryRepo.
class ToolRouter {
public:
    explicit ToolRouter(db::TelemetryRepo& repo);

    /// OpenAI-format tool schema definitions for all read-only SRE tools.
    [[nodiscard]] static const nlohmann::json& tool_schemas();

    /// Executes a named read-only tool against PostgreSQL 16 telemetry for incident_id.
    [[nodiscard]] ToolExecutionResult execute(const std::string& incident_id,
                                              const std::string& default_anchor_ts,
                                              const std::string& tool_name,
                                              const nlohmann::json& args);

private:
    db::TelemetryRepo& repo_;
};

}  // namespace rca::agent
