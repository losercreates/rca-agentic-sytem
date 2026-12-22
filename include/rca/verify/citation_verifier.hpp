#pragma once

#include <optional>
#include <string>
#include <unordered_set>

#include <nlohmann/json.hpp>

#include "rca/core/types.hpp"

namespace rca::verify {

/// Deterministic RCA JSON schema validator and evidence citation verifier.
class CitationVerifier {
public:
    /// Parses a JSON object from raw LLM text (stripping optional markdown code fences).
    [[nodiscard]] static std::optional<nlohmann::json> extract_json_object(
        const std::string& raw_text);

    /// Validates RCA JSON schema and verifies all cited evidence_ids against allowed_evidence_ids.
    [[nodiscard]] static core::VerificationResult validate_and_verify(
        const nlohmann::json& candidate,
        const std::unordered_set<std::string>& allowed_evidence_ids,
        const std::string& incident_id,
        const std::string& report_id,
        core::RcaReport& report_out);
};

}  // namespace rca::verify
