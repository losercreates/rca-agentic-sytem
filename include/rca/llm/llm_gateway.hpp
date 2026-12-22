#pragma once

#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "rca/config/config.hpp"
#include "rca/llm/http_client.hpp"
#include "rca/redis/redis_client.hpp"

namespace rca::llm {

struct ToolCallRequest {
    std::string id;
    std::string name;
    nlohmann::json arguments = nlohmann::json::object();
};

struct ChatCompletionResponse {
    std::string content;
    std::vector<ToolCallRequest> tool_calls;
    int prompt_tokens = 0;
    int completion_tokens = 0;
    double estimated_cost_usd = 0.0;
    int latency_ms = 0;
    nlohmann::json raw_response = nlohmann::json::object();
};

/// Provider-agnostic OpenAI-compatible LLM Gateway targeting OpenRouter or Gemini Tier 1.
class LlmGateway {
public:
    LlmGateway(config::LlmBudgetConfig config,
               HttpTransport& transport,
               redis::RedisClient* redis = nullptr,
               int base_backoff_ms = 500);

    [[nodiscard]] ChatCompletionResponse chat_completion(
        const nlohmann::json& messages,
        const nlohmann::json& tools = nlohmann::json::array(),
        bool require_json_object = false);

    [[nodiscard]] double estimate_cost_usd(int prompt_tokens, int completion_tokens) const;

    [[nodiscard]] const config::LlmBudgetConfig& config() const { return config_; }

private:
    config::LlmBudgetConfig config_;
    HttpTransport& transport_;
    redis::RedisClient* redis_;
    int base_backoff_ms_;
};

}  // namespace rca::llm
