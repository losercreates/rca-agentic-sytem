#include <gtest/gtest.h>

#include <queue>
#include <string>

#include "rca/config/config.hpp"
#include "rca/llm/http_client.hpp"
#include "rca/llm/llm_gateway.hpp"

namespace {

class MockHttpTransport final : public rca::llm::HttpTransport {
public:
    std::queue<rca::llm::HttpResponse> responses;
    int call_count = 0;
    std::string last_url;
    std::string last_body;

    rca::llm::HttpResponse post_json(
        const std::string& url,
        const std::vector<std::pair<std::string, std::string>>& /*headers*/,
        const std::string& json_body,
        int /*timeout_ms*/) override {
        ++call_count;
        last_url = url;
        last_body = json_body;
        auto r = responses.front();
        responses.pop();
        return r;
    }
};

rca::config::LlmBudgetConfig make_test_cfg() {
    rca::config::LlmBudgetConfig cfg;
    cfg.provider = "openrouter";
    cfg.base_url = "https://openrouter.ai/api/v1";
    cfg.api_key = "sk-test-mock";
    cfg.model = "google/gemini-2.5-flash";
    cfg.max_http_retries = 3;
    cfg.input_cost_per_1m_usd = 0.15;
    cfg.output_cost_per_1m_usd = 0.60;
    return cfg;
}

TEST(LlmGatewayTest, Retries429And503WithBackoffAndParsesToolCalls) {
    MockHttpTransport mock;
    mock.responses.push({429, R"({"error":"rate limited"})", 0, ""});
    mock.responses.push({503, R"({"error":"upstream unavailable"})", std::nullopt, ""});

    const nlohmann::json ok_body{
        {"choices", {{
            {"message", {
                {"role", "assistant"},
                {"content", nullptr},
                {"tool_calls", {{
                    {"id", "call_1"},
                    {"type", "function"},
                    {"function", {
                        {"name", "search_logs"},
                        {"arguments", R"({"service":"order-service","limit":5})"}
                    }}
                }}}
            }}
        }}},
        {"usage", {{"prompt_tokens", 1000}, {"completion_tokens", 500}}}
    };
    mock.responses.push({200, ok_body.dump(), std::nullopt, ""});

    rca::llm::LlmGateway gw(make_test_cfg(), mock, /*redis=*/nullptr, /*base_backoff_ms=*/1);
    const auto resp = gw.chat_completion(
        nlohmann::json::array({{{"role", "user"}, {"content", "investigate"}}}),
        nlohmann::json::array({{{"type", "function"}}}),
        false);

    EXPECT_EQ(mock.call_count, 3);
    EXPECT_EQ(mock.last_url, "https://openrouter.ai/api/v1/chat/completions");
    ASSERT_EQ(resp.tool_calls.size(), 1U);
    EXPECT_EQ(resp.tool_calls[0].id, "call_1");
    EXPECT_EQ(resp.tool_calls[0].name, "search_logs");
    EXPECT_EQ(resp.tool_calls[0].arguments.at("service"), "order-service");
    EXPECT_EQ(resp.prompt_tokens, 1000);
    EXPECT_EQ(resp.completion_tokens, 500);
    EXPECT_NEAR(resp.estimated_cost_usd, 0.00045, 1e-9);
}

TEST(LlmGatewayTest, ThrowsImmediatelyOnNonRetryable400) {
    MockHttpTransport mock;
    mock.responses.push({400, R"({"error":"bad request"})", std::nullopt, ""});

    rca::llm::LlmGateway gw(make_test_cfg(), mock, /*redis=*/nullptr, /*base_backoff_ms=*/1);
    EXPECT_THROW(
        static_cast<void>(gw.chat_completion(nlohmann::json::array({{{"role", "user"}, {"content", "hi"}}}))),
        std::runtime_error);
    EXPECT_EQ(mock.call_count, 1);
}

}  // namespace
