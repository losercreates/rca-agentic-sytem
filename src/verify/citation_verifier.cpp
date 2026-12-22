#include "rca/verify/citation_verifier.hpp"

#include <cctype>
#include <string>
#include <unordered_set>

namespace rca::verify {
namespace {

std::string trim_ws(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
        s.erase(s.begin());
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
        s.pop_back();
    }
    return s;
}

bool is_nonempty_str(const nlohmann::json& obj, const char* key) {
    return obj.contains(key) && obj[key].is_string() && !obj[key].get_ref<const std::string&>().empty();
}

void verify_evidence_array(const nlohmann::json& arr,
                           const std::string& context_label,
                           const std::unordered_set<std::string>& allowed,
                           std::vector<std::string>& parsed_ids,
                           std::vector<std::string>& schema_errors,
                           std::vector<std::string>& hallucinated_ids,
                           std::unordered_set<std::string>& seen_hallucinated,
                           int& total_citations,
                           int& verified_citations,
                           bool require_nonempty) {
    if (!arr.is_array()) {
        schema_errors.push_back(context_label + ".evidence_ids must be an array");
        return;
    }
    if (require_nonempty && arr.empty()) {
        schema_errors.push_back(context_label + ".evidence_ids must not be empty");
        return;
    }
    for (std::size_t i = 0; i < arr.size(); ++i) {
        if (!arr[i].is_string() || arr[i].get_ref<const std::string&>().empty()) {
            schema_errors.push_back(context_label + ".evidence_ids[" + std::to_string(i) +
                                    "] must be a non-empty string");
            continue;
        }
        const auto& id = arr[i].get_ref<const std::string&>();
        parsed_ids.push_back(id);
        ++total_citations;
        if (allowed.find(id) != allowed.end()) {
            ++verified_citations;
        } else if (seen_hallucinated.insert(id).second) {
            hallucinated_ids.push_back(id);
        }
    }
}

}  // namespace

std::optional<nlohmann::json> CitationVerifier::extract_json_object(const std::string& raw_text) {
    auto s = trim_ws(raw_text);
    if (s.empty()) {
        return std::nullopt;
    }

    // Strip optional ```json ... ``` or ``` ... ``` fences
    if (s.rfind("```", 0) == 0) {
        const auto nl = s.find('\n');
        if (nl != std::string::npos) {
            s = s.substr(nl + 1);
        }
        const auto end_fence = s.rfind("```");
        if (end_fence != std::string::npos) {
            s = s.substr(0, end_fence);
        }
        s = trim_ws(std::move(s));
    }

    try {
        auto parsed = nlohmann::json::parse(s);
        if (parsed.is_object()) {
            return parsed;
        }
    } catch (...) {
        // Fallback: extract substring from outermost '{' to '}'
        const auto first = s.find('{');
        const auto last = s.rfind('}');
        if (first != std::string::npos && last != std::string::npos && last > first) {
            try {
                auto parsed = nlohmann::json::parse(s.substr(first, last - first + 1));
                if (parsed.is_object()) {
                    return parsed;
                }
            } catch (...) {
                return std::nullopt;
            }
        }
    }
    return std::nullopt;
}

core::VerificationResult CitationVerifier::validate_and_verify(
    const nlohmann::json& candidate,
    const std::unordered_set<std::string>& allowed_evidence_ids,
    const std::string& incident_id,
    const std::string& report_id,
    core::RcaReport& report_out) {
    core::VerificationResult ver;
    std::unordered_set<std::string> seen_hallucinated;

    report_out = core::RcaReport{};
    report_out.report_id = report_id;
    report_out.incident_id = incident_id;

    if (!candidate.is_object()) {
        ver.schema_errors.emplace_back("Root RCA payload must be a JSON object");
        return ver;
    }

    if (is_nonempty_str(candidate, "root_cause_service")) {
        report_out.root_cause_service = candidate["root_cause_service"].get<std::string>();
    } else {
        ver.schema_errors.emplace_back("root_cause_service must be a non-empty string");
    }

    if (is_nonempty_str(candidate, "root_cause_summary")) {
        report_out.root_cause_summary = candidate["root_cause_summary"].get<std::string>();
    } else {
        ver.schema_errors.emplace_back("root_cause_summary must be a non-empty string");
    }

    if (candidate.contains("confidence_score") && candidate["confidence_score"].is_number()) {
        const double conf = candidate["confidence_score"].get<double>();
        if (conf < 0.0 || conf > 1.0) {
            ver.schema_errors.emplace_back("confidence_score must be in [0.0, 1.0]");
        } else {
            report_out.confidence_score = conf;
        }
    } else {
        ver.schema_errors.emplace_back("confidence_score must be a number in [0.0, 1.0]");
    }

    // Validate timeline[]
    if (!candidate.contains("timeline") || !candidate["timeline"].is_array() ||
        candidate["timeline"].empty()) {
        ver.schema_errors.emplace_back("timeline must be a non-empty array");
    } else {
        for (std::size_t i = 0; i < candidate["timeline"].size(); ++i) {
            const auto& item = candidate["timeline"][i];
            const std::string ctx = "timeline[" + std::to_string(i) + "]";
            if (!item.is_object()) {
                ver.schema_errors.push_back(ctx + " must be an object");
                continue;
            }
            core::RcaTimelineEntry entry;
            if (is_nonempty_str(item, "ts")) entry.ts = item["ts"].get<std::string>();
            else ver.schema_errors.push_back(ctx + ".ts must be a non-empty string");

            if (is_nonempty_str(item, "service")) entry.service = item["service"].get<std::string>();
            else ver.schema_errors.push_back(ctx + ".service must be a non-empty string");

            if (is_nonempty_str(item, "event")) entry.event = item["event"].get<std::string>();
            else ver.schema_errors.push_back(ctx + ".event must be a non-empty string");

            if (item.contains("evidence_ids")) {
                verify_evidence_array(item["evidence_ids"], ctx, allowed_evidence_ids,
                                      entry.evidence_ids, ver.schema_errors, ver.hallucinated_ids,
                                      seen_hallucinated, ver.total_citations, ver.verified_citations,
                                      /*require_nonempty=*/false);
            } else {
                ver.schema_errors.push_back(ctx + ".evidence_ids is required");
            }
            report_out.timeline.push_back(std::move(entry));
        }
    }

    // Validate claims[] (each claim MUST attach >= 1 evidence_id)
    if (!candidate.contains("claims") || !candidate["claims"].is_array() ||
        candidate["claims"].empty()) {
        ver.schema_errors.emplace_back("claims must be a non-empty array");
    } else {
        for (std::size_t i = 0; i < candidate["claims"].size(); ++i) {
            const auto& item = candidate["claims"][i];
            const std::string ctx = "claims[" + std::to_string(i) + "]";
            if (!item.is_object()) {
                ver.schema_errors.push_back(ctx + " must be an object");
                continue;
            }
            core::RcaClaim claim;
            if (is_nonempty_str(item, "claim")) claim.claim = item["claim"].get<std::string>();
            else ver.schema_errors.push_back(ctx + ".claim must be a non-empty string");

            if (item.contains("evidence_ids")) {
                verify_evidence_array(item["evidence_ids"], ctx, allowed_evidence_ids,
                                      claim.evidence_ids, ver.schema_errors, ver.hallucinated_ids,
                                      seen_hallucinated, ver.total_citations, ver.verified_citations,
                                      /*require_nonempty=*/true);
            } else {
                ver.schema_errors.push_back(ctx + ".evidence_ids is required");
            }
            report_out.claims.push_back(std::move(claim));
        }
    }

    // Validate recommended_mitigation
    if (!candidate.contains("recommended_mitigation")) {
        ver.schema_errors.emplace_back("recommended_mitigation is required");
    } else {
        const auto& mit = candidate["recommended_mitigation"];
        bool has_mit = false;
        if (mit.is_object() && !mit.empty()) {
            has_mit = true;
        } else if (mit.is_array() && !mit.empty()) {
            has_mit = true;
        }
        if (!has_mit) {
            ver.schema_errors.emplace_back("recommended_mitigation must be non-empty");
        } else {
            report_out.recommended_mitigation = mit;
        }
    }

    ver.citation_precision =
        ver.total_citations > 0
            ? static_cast<double>(ver.verified_citations) / static_cast<double>(ver.total_citations)
            : 0.0;
    ver.valid = ver.schema_errors.empty() && ver.hallucinated_ids.empty();

    report_out.verified = ver.valid;
    report_out.hallucinated_ids = ver.hallucinated_ids;
    report_out.citation_precision = ver.citation_precision;
    return ver;
}

}  // namespace rca::verify
