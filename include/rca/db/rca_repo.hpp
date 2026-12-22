#pragma once

#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "rca/core/types.hpp"
#include "rca/db/pg_client.hpp"

namespace rca::db {

/// Parameterized PostgreSQL 16 repository for investigation tool_calls and rca_reports.
class RcaRepo {
public:
    explicit RcaRepo(PgClient& pg);

    void update_incident_status(const std::string& incident_id, const std::string& status);

    /// Removes prior tool_calls for an incident when starting a fresh investigation run.
    void clear_tool_calls(const std::string& incident_id);

    void insert_tool_call(const core::ToolCallRecord& record);

    void insert_rca_report(const core::RcaReport& report,
                           const nlohmann::json& raw_llm_response,
                           const nlohmann::json& verification_errors,
                           const std::string& llm_provider,
                           const std::string& llm_model);

    [[nodiscard]] std::optional<core::RcaReport> get_latest_rca_report(
        const std::string& incident_id);

    [[nodiscard]] std::vector<core::ToolCallRecord> get_tool_calls(
        const std::string& incident_id);

private:
    PgClient& pg_;
};

}  // namespace rca::db
