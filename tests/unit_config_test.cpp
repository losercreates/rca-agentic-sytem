#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "rca/config/config.hpp"
#include "rca/core/types.hpp"

namespace {

class ScopedEnvUnset {
public:
    explicit ScopedEnvUnset(std::vector<std::string> keys) {
        for (const auto& k : keys) {
            if (const char* v = std::getenv(k.c_str()); v != nullptr) {
                saved_.emplace_back(k, std::string(v));
                unsetenv(k.c_str());
            } else {
                saved_.emplace_back(k, std::nullopt);
            }
        }
    }

    ~ScopedEnvUnset() {
        for (const auto& [k, v] : saved_) {
            if (v.has_value()) {
                setenv(k.c_str(), v->c_str(), 1);
            } else {
                unsetenv(k.c_str());
            }
        }
    }

private:
    std::vector<std::pair<std::string, std::optional<std::string>>> saved_;
};

TEST(ConfigTest, LoadsFromDotenvFile) {
    ScopedEnvUnset guard({"PGHOST", "PGPORT", "PGDATABASE", "PGUSER", "REDIS_HOST", "REDIS_PORT",
                          "LLM_MAX_TOOL_CALLS"});
    const auto tmp = std::filesystem::temp_directory_path() /
                     ("rca_test_" +
                      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
                      ".env");
    {
        std::ofstream out(tmp);
        out << "# comment\n"
            << "PGHOST=127.0.0.1\n"
            << "PGPORT=5433\n"
            << "PGDATABASE=rca_test\n"
            << "PGUSER=rca_user\n"
            << "REDIS_HOST=127.0.0.1\n"
            << "REDIS_PORT=6380\n"
            << "LLM_MAX_TOOL_CALLS=6\n";
    }

    const auto cfg = rca::config::AppConfig::load(tmp);
    std::filesystem::remove(tmp);

    EXPECT_EQ(cfg.postgres.host, "127.0.0.1");
    EXPECT_EQ(cfg.postgres.port, 5433);
    EXPECT_EQ(cfg.postgres.database, "rca_test");
    EXPECT_EQ(cfg.redis.port, 6380);
    EXPECT_EQ(cfg.llm.max_tool_calls, 6);
}

TEST(ConfigTest, RejectsInvalidPort) {
    ScopedEnvUnset guard({"PGPORT"});
    const auto tmp = std::filesystem::temp_directory_path() / "rca_bad_port.env";
    {
        std::ofstream out(tmp);
        out << "PGPORT=70000\n";
    }
    EXPECT_THROW(static_cast<void>(rca::config::AppConfig::load(tmp)), std::out_of_range);
    std::filesystem::remove(tmp);
}

TEST(CoreTypesTest, RcaReportJsonRoundtrip) {
    rca::core::RcaReport report;
    report.report_id = "rep_01";
    report.incident_id = "inc_01";
    report.root_cause_service = "order-service";
    report.root_cause_summary = "Connection pool exhausted.";
    report.confidence_score = 0.94;
    report.claims.push_back({"Pool hit 100%", {"mw_01", "log_01"}});
    report.verified = true;
    report.citation_precision = 1.0;

    const nlohmann::json j = report;
    EXPECT_EQ(j.at("root_cause_service"), "order-service");
    EXPECT_EQ(j.at("claims").size(), 1U);
    EXPECT_EQ(j.at("claims")[0].at("evidence_ids").size(), 2U);
    EXPECT_TRUE(j.at("verified").get<bool>());
}

}  // namespace
