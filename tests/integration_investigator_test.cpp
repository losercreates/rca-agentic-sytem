#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <functional>
#include <queue>
#include <string>

#include "rca/agent/investigator.hpp"
#include "rca/config/config.hpp"
#include "rca/db/pg_client.hpp"
#include "rca/db/rca_repo.hpp"
#include "rca/db/telemetry_repo.hpp"
#include "rca/ingest/bundle_loader.hpp"
#include "rca/ingest/stream_ingestor.hpp"
#include "rca/llm/http_client.hpp"
#include "rca/llm/llm_gateway.hpp"
#include "rca/redis/redis_client.hpp"

namespace {

class ScriptedHttpTransport final : public rca::llm::HttpTransport {
public:
    using Responder = std::function<rca::llm::HttpResponse(const nlohmann::json& req)>;
    std::queue<Responder> handlers;
    int calls = 0;

    rca::llm::HttpResponse post_json(
        const std::string& /*url*/,
        const std::vector<std::pair<std::string, std::string>>& /*headers*/,
        const std::string& json_body,
        int /*timeout_ms*/) override {
        ++calls;
        const auto req = nlohmann::json::parse(json_body);
        auto fn = handlers.front();
        handlers.pop();
        return fn(req);
    }
};

nlohmann::json tool_call_msg(const std::string& id,
                             const std::string& name,
                             const nlohmann::json& args) {
    return {
        {"id", id},
        {"type", "function"},
        {"function", {{"name", name}, {"arguments", args.dump()}}},
    };
}

rca::llm::HttpResponse make_tool_resp(const std::vector<nlohmann::json>& tcs,
                                      int p_tok = 400,
                                      int c_tok = 100) {
    const nlohmann::json body{
        {"choices", {{{"message", {{"role", "assistant"}, {"content", nullptr}, {"tool_calls", tcs}}}}}},
        {"usage", {{"prompt_tokens", p_tok}, {"completion_tokens", c_tok}}},
    };
    return {200, body.dump(), std::nullopt, ""};
}

rca::llm::HttpResponse make_text_resp(const nlohmann::json& rca_obj,
                                      int p_tok = 500,
                                      int c_tok = 250) {
    const nlohmann::json body{
        {"choices", {{{"message", {{"role", "assistant"}, {"content", rca_obj.dump()}}}}}},
        {"usage", {{"prompt_tokens", p_tok}, {"completion_tokens", c_tok}}},
    };
    return {200, body.dump(), std::nullopt, ""};
}

void ensure_scenario_01_ingested(rca::db::TelemetryRepo& repo,
                                 rca::redis::RedisClient& redis) {
    const std::string inc_id = "inc_syn_01_db_pool_exhaustion";
    if (repo.get_incident(inc_id).has_value()) {
        return;
    }
    const std::filesystem::path bundle_dir = "data/synthetic/01_db_pool_exhaustion";
    if (!std::filesystem::exists(bundle_dir / "incident.json")) {
        return;
    }
    const auto bundle = rca::ingest::BundleLoader::load_directory(bundle_dir);
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::string stream_key = "rca:test:inv:01:" + std::to_string(nonce);
    rca::ingest::StreamIngestor ingestor(redis, repo);
    static_cast<void>(ingestor.ingest_bundle(bundle, stream_key, "test_inv_workers", "w1"));
    static_cast<void>(redis.del_key(stream_key));
}

nlohmann::json extract_last_tool_payload(const nlohmann::json& req) {
    const auto& msgs = req.at("messages");
    for (auto it = msgs.rbegin(); it != msgs.rend(); ++it) {
        if (it->value("role", "") == "tool") {
            return nlohmann::json::parse(it->at("content").get<std::string>());
        }
    }
    return nlohmann::json::object();
}

}  // namespace

TEST(IntegrationInvestigatorTest, HappyPathAndSelfCorrectionRetryWithLiveDb) {
    auto cfg = rca::config::AppConfig::load();
    cfg.llm.api_key = "sk-test-scripted";
    cfg.llm.max_tool_calls = 6;

    rca::db::PgClient pg(cfg.postgres);
    rca::db::TelemetryRepo telemetry_repo(pg);
    rca::db::RcaRepo rca_repo(pg);
    rca::redis::RedisClient redis(cfg.redis);

    ensure_scenario_01_ingested(telemetry_repo, redis);
    const std::string inc_id = "inc_syn_01_db_pool_exhaustion";
    if (!telemetry_repo.get_incident(inc_id).has_value()) {
        GTEST_SKIP() << "Scenario 01 not available in DB or data/synthetic";
    }

    // 1. Happy path + hallucination self-correction retry
    ScriptedHttpTransport mock;
    std::string observed_log_id;
    std::string observed_mw_id;

    mock.handlers.push([](const nlohmann::json&) {
        return make_tool_resp({
            tool_call_msg("tc_1", "search_logs",
                          {{"service", "order-service"}, {"severity", "ERROR"}, {"limit", 3}}),
            tool_call_msg("tc_2", "query_metrics",
                          {{"service", "order-service"}, {"only_anomalies", true}}),
        });
    });

    // Turn 2: LLM returns hallucinated log_id -> triggers citation retry
    mock.handlers.push([&](const nlohmann::json& req) {
        // Grab real evidence IDs from prior tool messages
        const auto& msgs = req.at("messages");
        for (const auto& m : msgs) {
            if (m.value("role", "") == "tool") {
                const auto p = nlohmann::json::parse(m.at("content").get<std::string>());
                if (p.contains("logs") && !p["logs"].empty()) {
                    observed_log_id = p["logs"][0].at("log_id").get<std::string>();
                }
                if (p.contains("metric_windows") && !p["metric_windows"].empty()) {
                    observed_mw_id = p["metric_windows"][0].at("metric_window_id").get<std::string>();
                }
            }
        }
        return make_text_resp({
            {"root_cause_service", "order-service"},
            {"root_cause_summary", "HikariPool-1 exhausted."},
            {"confidence_score", 0.91},
            {"timeline", {{
                {"ts", "2026-01-15T10:15:00Z"},
                {"service", "order-service"},
                {"event", "Pool saturated"},
                {"evidence_ids", {observed_mw_id}}
            }}},
            {"claims", {{
                {"claim", "Connection pool timeouts observed"},
                {"evidence_ids", {"log_99_hallucinated"}}
            }}},
            {"recommended_mitigation", {
                {"immediate_actions", {"Restart pods"}},
                {"long_term_fixes", {"Add leak detection"}}
            }}
        });
    });

    // Turn 3 (self-correction retry): uses exact real IDs
    mock.handlers.push([&](const nlohmann::json& req) {
        EXPECT_FALSE(req.contains("tools"));
        return make_text_resp({
            {"root_cause_service", "order-service"},
            {"root_cause_summary", "HikariPool-1 exhausted while postgres CPU stayed normal."},
            {"confidence_score", 0.94},
            {"timeline", {{
                {"ts", "2026-01-15T10:15:00Z"},
                {"service", "order-service"},
                {"event", "Pool saturated"},
                {"evidence_ids", {observed_mw_id, observed_log_id}}
            }}},
            {"claims", {{
                {"claim", "Connection pool timeouts observed"},
                {"evidence_ids", {observed_log_id, observed_mw_id}}
            }}},
            {"recommended_mitigation", {
                {"immediate_actions", {"Restart pods"}},
                {"long_term_fixes", {"Add leak detection"}}
            }}
        });
    });

    rca::llm::LlmGateway gw(cfg.llm, mock, &redis, 1);
    rca::agent::Investigator inv(telemetry_repo, rca_repo, gw);
    const auto report = inv.investigate(inc_id);

    EXPECT_TRUE(report.verified);
    EXPECT_EQ(report.retry_count, 1);
    EXPECT_EQ(report.total_tool_calls, 2);
    EXPECT_DOUBLE_EQ(report.citation_precision, 1.0);
    EXPECT_EQ(report.root_cause_service, "order-service");

    const auto persisted = rca_repo.get_latest_rca_report(inc_id);
    ASSERT_TRUE(persisted.has_value());
    EXPECT_EQ(persisted->report_id, report.report_id);
    EXPECT_TRUE(persisted->verified);

    const auto calls = rca_repo.get_tool_calls(inc_id);
    EXPECT_EQ(calls.size(), 4U);  // 2 tool_call + 1 rca_synthesis + 1 citation_retry
}

TEST(IntegrationInvestigatorTest, EnforcesHardCapOfSixToolCallsAcrossParallelTurns) {
    auto cfg = rca::config::AppConfig::load();
    cfg.llm.api_key = "sk-test-scripted";
    cfg.llm.max_tool_calls = 6;

    rca::db::PgClient pg(cfg.postgres);
    rca::db::TelemetryRepo telemetry_repo(pg);
    rca::db::RcaRepo rca_repo(pg);
    rca::redis::RedisClient redis(cfg.redis);

    ensure_scenario_01_ingested(telemetry_repo, redis);
    const std::string inc_id = "inc_syn_01_db_pool_exhaustion";
    if (!telemetry_repo.get_incident(inc_id).has_value()) {
        GTEST_SKIP() << "Scenario 01 not available in DB";
    }

    ScriptedHttpTransport mock;
    // Turn 1: emits 4 parallel tool calls
    mock.handlers.push([](const nlohmann::json&) {
        return make_tool_resp({
            tool_call_msg("c1", "search_logs", {{"service", "order-service"}, {"limit", 2}}),
            tool_call_msg("c2", "query_metrics", {{"service", "order-service"}}),
            tool_call_msg("c3", "list_error_traces", {{"service", "order-service"}, {"limit", 2}}),
            tool_call_msg("c4", "get_recent_deploys", {{"window_minutes", 60}}),
        });
    });
    // Turn 2: emits 4 more parallel tool calls -> only 2 may execute (total cap 6!)
    mock.handlers.push([](const nlohmann::json&) {
        return make_tool_resp({
            tool_call_msg("c5", "search_logs", {{"service", "api-gateway"}, {"limit", 2}}),
            tool_call_msg("c6", "query_metrics", {{"service", "postgres-primary"}}),
            tool_call_msg("c7", "search_logs", {{"service", "auth-service"}, {"limit", 2}}),
            tool_call_msg("c8", "get_recent_deploys", {{"service", "order-service"}}),
        });
    });
    // Turn 3: forced synthesis (tools omitted)
    mock.handlers.push([](const nlohmann::json& req) {
        EXPECT_FALSE(req.contains("tools"));
        const auto last = extract_last_tool_payload(req);
        EXPECT_TRUE(last.contains("error"));

        // Find first real log_id from earlier tool results
        std::string real_log;
        for (const auto& m : req.at("messages")) {
            if (m.value("role", "") == "tool") {
                const auto p = nlohmann::json::parse(m.at("content").get<std::string>());
                if (p.contains("logs") && !p["logs"].empty()) {
                    real_log = p["logs"][0].at("log_id").get<std::string>();
                    break;
                }
            }
        }
        return make_text_resp({
            {"root_cause_service", "order-service"},
            {"root_cause_summary", "Pool saturated."},
            {"confidence_score", 0.9},
            {"timeline", {{
                {"ts", "2026-01-15T10:15:00Z"},
                {"service", "order-service"},
                {"event", "Error burst"},
                {"evidence_ids", {real_log}}
            }}},
            {"claims", {{
                {"claim", "Errors logged"},
                {"evidence_ids", {real_log}}
            }}},
            {"recommended_mitigation", {
                {"immediate_actions", {"Restart pods"}},
                {"long_term_fixes", {"Fix leak"}}
            }}
        });
    });

    rca::llm::LlmGateway gw(cfg.llm, mock, &redis, 1);
    rca::agent::Investigator inv(telemetry_repo, rca_repo, gw);
    const auto report = inv.investigate(inc_id);

    EXPECT_EQ(report.total_tool_calls, 6);
    EXPECT_TRUE(report.verified);
    EXPECT_EQ(report.retry_count, 0);
}

TEST(IntegrationInvestigatorTest, EnforcesTokenBudgetGuardAndPersistentHallucination) {
    auto cfg = rca::config::AppConfig::load();
    cfg.llm.api_key = "sk-test-scripted";
    cfg.llm.max_tokens_per_incident = 1000;

    rca::db::PgClient pg(cfg.postgres);
    rca::db::TelemetryRepo telemetry_repo(pg);
    rca::db::RcaRepo rca_repo(pg);
    rca::redis::RedisClient redis(cfg.redis);

    ensure_scenario_01_ingested(telemetry_repo, redis);
    const std::string inc_id = "inc_syn_01_db_pool_exhaustion";
    if (!telemetry_repo.get_incident(inc_id).has_value()) {
        GTEST_SKIP() << "Scenario 01 not available in DB";
    }

    // Persistent hallucination across initial synthesis + 1 retry -> verified=false, retry_count=1
    ScriptedHttpTransport mock;
    mock.handlers.push([](const nlohmann::json&) {
        return make_tool_resp({tool_call_msg("c1", "search_logs", {{"limit", 1}})}, 100, 50);
    });
    mock.handlers.push([](const nlohmann::json&) {
        return make_text_resp({
            {"root_cause_service", "order-service"},
            {"root_cause_summary", "Test."},
            {"confidence_score", 0.8},
            {"timeline", {{{"ts", "2026-01-15T10:15:00Z"}, {"service", "order-service"}, {"event", "e"}, {"evidence_ids", {"fake_1"}}}}},
            {"claims", {{{"claim", "c"}, {"evidence_ids", {"fake_2"}}}}},
            {"recommended_mitigation", {{"immediate_actions", {"Restart"}}}}
        }, 100, 50);
    });
    mock.handlers.push([](const nlohmann::json&) {
        return make_text_resp({
            {"root_cause_service", "order-service"},
            {"root_cause_summary", "Still hallucinating."},
            {"confidence_score", 0.8},
            {"timeline", {{{"ts", "2026-01-15T10:15:00Z"}, {"service", "order-service"}, {"event", "e"}, {"evidence_ids", {"fake_3"}}}}},
            {"claims", {{{"claim", "c"}, {"evidence_ids", {"fake_4"}}}}},
            {"recommended_mitigation", {{"immediate_actions", {"Restart"}}}}
        }, 100, 50);
    });

    rca::llm::LlmGateway gw(cfg.llm, mock, &redis, 1);
    rca::agent::Investigator inv(telemetry_repo, rca_repo, gw);
    const auto report = inv.investigate(inc_id);

    EXPECT_FALSE(report.verified);
    EXPECT_EQ(report.retry_count, 1);
    EXPECT_EQ(report.hallucinated_ids.size(), 2U);
    EXPECT_DOUBLE_EQ(report.citation_precision, 0.0);

    // Budget guard: 1 turn exceeds 1000 tokens -> immediately stops before extra LLM calls
    ScriptedHttpTransport mock_budget;
    mock_budget.handlers.push([](const nlohmann::json&) {
        return make_tool_resp({tool_call_msg("c1", "search_logs", {{"limit", 1}})}, 900, 200);
    });
    rca::llm::LlmGateway gw_budget(cfg.llm, mock_budget, &redis, 1);
    rca::agent::Investigator inv_budget(telemetry_repo, rca_repo, gw_budget);
    const auto budget_rep = inv_budget.investigate(inc_id);
    EXPECT_EQ(mock_budget.calls, 1);
    EXPECT_FALSE(budget_rep.verified);
}
