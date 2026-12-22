#include <gtest/gtest.h>

#include <string>
#include <unordered_set>

#include "rca/verify/citation_verifier.hpp"

namespace {

using rca::verify::CitationVerifier;

nlohmann::json valid_rca_json() {
    return {
        {"root_cause_service", "order-service"},
        {"root_cause_summary", "Connection pool exhausted while postgres-primary CPU stayed normal."},
        {"confidence_score", 0.93},
        {"timeline", {{
            {"ts", "2026-01-15T10:15:00Z"},
            {"service", "order-service"},
            {"event", "HikariPool-1 saturated"},
            {"evidence_ids", {"mw_01_order_db_pool_01", "log_01_00400"}}
        }}},
        {"claims", {{
            {"claim", "order-service timed out acquiring DB connections"},
            {"evidence_ids", {"log_01_00400", "span_01_00010"}}
        }}},
        {"recommended_mitigation", {
            {"immediate_actions", {"Restart order-service pods"}},
            {"long_term_fixes", {"Enforce transaction timeouts"}}
        }}
    };
}

TEST(CitationVerifierTest, StripsMarkdownFencesAndExtractsJson) {
    const std::string raw = "Here is the analysis:\n```json\n" + valid_rca_json().dump(2) + "\n```\n";
    const auto parsed = CitationVerifier::extract_json_object(raw);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->at("root_cause_service"), "order-service");
}

TEST(CitationVerifierTest, AcceptsFullyVerifiedCitations) {
    const std::unordered_set<std::string> allowed = {
        "mw_01_order_db_pool_01",
        "log_01_00400",
        "span_01_00010",
    };
    rca::core::RcaReport report;
    const auto ver = CitationVerifier::validate_and_verify(
        valid_rca_json(), allowed, "inc_01", "rep_01", report);

    EXPECT_TRUE(ver.valid);
    EXPECT_TRUE(ver.schema_errors.empty());
    EXPECT_TRUE(ver.hallucinated_ids.empty());
    EXPECT_EQ(ver.total_citations, 4);
    EXPECT_EQ(ver.verified_citations, 4);
    EXPECT_DOUBLE_EQ(ver.citation_precision, 1.0);
    EXPECT_TRUE(report.verified);
}

TEST(CitationVerifierTest, FlagsHallucinatedEvidenceIdsAndComputesPrecision) {
    const std::unordered_set<std::string> allowed = {
        "mw_01_order_db_pool_01",
        "span_01_00010",
    };
    rca::core::RcaReport report;
    const auto ver = CitationVerifier::validate_and_verify(
        valid_rca_json(), allowed, "inc_01", "rep_01", report);

    EXPECT_FALSE(ver.valid);
    ASSERT_EQ(ver.hallucinated_ids.size(), 1U);
    EXPECT_EQ(ver.hallucinated_ids[0], "log_01_00400");
    EXPECT_EQ(ver.total_citations, 4);
    EXPECT_EQ(ver.verified_citations, 2);
    EXPECT_DOUBLE_EQ(ver.citation_precision, 0.5);
    EXPECT_FALSE(report.verified);
}

TEST(CitationVerifierTest, RejectsEmptyClaimEvidenceAndInvalidConfidence) {
    auto j = valid_rca_json();
    j["confidence_score"] = 1.4;
    j["claims"][0]["evidence_ids"] = nlohmann::json::array();

    const std::unordered_set<std::string> allowed = {"mw_01_order_db_pool_01", "log_01_00400"};
    rca::core::RcaReport report;
    const auto ver = CitationVerifier::validate_and_verify(j, allowed, "inc_01", "rep_01", report);

    EXPECT_FALSE(ver.valid);
    EXPECT_GE(ver.schema_errors.size(), 2U);
}

}  // namespace
