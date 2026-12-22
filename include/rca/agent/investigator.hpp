#pragma once

#include <string>

#include "rca/core/types.hpp"
#include "rca/db/rca_repo.hpp"
#include "rca/db/telemetry_repo.hpp"
#include "rca/llm/llm_gateway.hpp"

namespace rca::agent {

/// Bounded investigation state machine (max 6 tool calls, token/USD budget guards,
/// deterministic citation verification, and <= 1 self-correction retry).
class Investigator {
public:
    Investigator(db::TelemetryRepo& telemetry_repo,
                 db::RcaRepo& rca_repo,
                 llm::LlmGateway& gateway);

    [[nodiscard]] core::RcaReport investigate(const std::string& incident_id);

private:
    db::TelemetryRepo& telemetry_repo_;
    db::RcaRepo& rca_repo_;
    llm::LlmGateway& gateway_;
};

}  // namespace rca::agent
