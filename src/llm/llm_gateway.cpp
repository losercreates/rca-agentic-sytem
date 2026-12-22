#include "rca/llm/llm_gateway.hpp"

#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace rca::llm {
namespace {

std::string build_completions_url(const std::string& base_url) {
    if (base_url.empty()) {
        throw std::invalid_argument("LLM_BASE_URL must not be empty");
    }
    if (base_url.back() == '/') {
        return base_url + "chat/completions";
    }
    return base_url + "/chat/completions";
}

bool is_retryable_status(long status) {
    return status == 0 || status == 429 || (status >= 500 && status <= 599);
}

}  // namespace

LlmGateway::LlmGateway(config::LlmBudgetConfig config,
                       HttpTransport& transport,
                       redis::RedisClient* redis,
                       int base_backoff_ms)
    : config_(std::move(config)),
      transport_(transport),
      redis_(redis),
      base_backoff_ms_(std::max(1, base_backoff_ms)) {}

double LlmGateway::estimate_cost_usd(int prompt_tokens, int completion_tokens) const {
    const double in_cost =
        (static_cast<double>(prompt_tokens) / 1'000'000.0) * config_.input_cost_per_1m_usd;
    const double out_cost =
        (static_cast<double>(completion_tokens) / 1'000'000.0) * config_.output_cost_per_1m_usd;
    return in_cost + out_cost;
}

ChatCompletionResponse LlmGateway::chat_completion(const nlohmann::json& messages,
                                                   const nlohmann::json& tools,
                                                   bool require_json_object) {
    if (config_.api_key.empty()) {
        throw std::runtime_error("LLM_API_KEY is not configured");
    }

    const std::string url = build_completions_url(config_.base_url);
    nlohmann::json payload{
        {"model", config_.model},
        {"messages", messages},
        {"temperature", 0.1},
        {"max_tokens", 2048},
    };
    if (!tools.empty()) {
        payload["tools"] = tools;
        payload["tool_choice"] = "auto";
    } else if (require_json_object) {
        payload["response_format"] = nlohmann::json{{"type", "json_object"}};
    }

    const std::string body = payload.dump();
    std::vector<std::pair<std::string, std::string>> headers = {
        {"Authorization", "Bearer " + config_.api_key},
    };
    if (config_.provider == "openrouter") {
        headers.emplace_back("X-Title", "Cognitive-SRE-RCA-Engine");
    }

    // Apply Redis token-bucket rate limit before outbound LLM call
    if (redis_ != nullptr) {
        const std::string bucket = "rca:llm:ratelimit:" + config_.provider;
        const int capacity = std::max(2, static_cast<int>(config_.rate_limit_rps * 2.0));
        for (int wait_i = 0; wait_i < 5; ++wait_i) {
            if (redis_->allow_rate_limit(bucket, capacity, config_.rate_limit_rps)) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(base_backoff_ms_));
        }
    }

    const auto t_start = std::chrono::steady_clock::now();
    HttpResponse resp;
    for (int attempt = 0; attempt <= config_.max_http_retries; ++attempt) {
        resp = transport_.post_json(url, headers, body, config_.http_timeout_ms);
        if (resp.status_code >= 200 && resp.status_code < 300) {
            break;
        }
        if (!is_retryable_status(resp.status_code) || attempt == config_.max_http_retries) {
            throw std::runtime_error(
                "LLM API request failed (HTTP " + std::to_string(resp.status_code) + "): " +
                (resp.error_message.empty() ? resp.body.substr(0, 300) : resp.error_message));
        }
        int delay_ms = base_backoff_ms_ * (1 << attempt);
        if (resp.retry_after_seconds.has_value()) {
            delay_ms = std::max(delay_ms, *resp.retry_after_seconds * 1000);
        }
        delay_ms = std::min(delay_ms, 8000);
        std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
    }
    const auto t_end = std::chrono::steady_clock::now();

    const auto raw = nlohmann::json::parse(resp.body);
    if (!raw.contains("choices") || !raw["choices"].is_array() || raw["choices"].empty()) {
        throw std::runtime_error("LLM response missing choices[]");
    }

    const auto& msg = raw["choices"][0].at("message");
    ChatCompletionResponse out;
    out.raw_response = raw;
    out.latency_ms =
        static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(t_end - t_start)
                             .count());

    if (msg.contains("content") && msg["content"].is_string()) {
        out.content = msg["content"].get<std::string>();
    }

    if (msg.contains("tool_calls") && msg["tool_calls"].is_array()) {
        for (const auto& tc : msg["tool_calls"]) {
            ToolCallRequest req;
            req.id = tc.value("id", "");
            const auto& fn = tc.at("function");
            req.name = fn.at("name").get<std::string>();
            if (fn.contains("arguments")) {
                if (fn["arguments"].is_string()) {
                    const auto arg_str = fn["arguments"].get<std::string>();
                    req.arguments =
                        arg_str.empty() ? nlohmann::json::object() : nlohmann::json::parse(arg_str);
                } else if (fn["arguments"].is_object()) {
                    req.arguments = fn["arguments"];
                }
            }
            out.tool_calls.push_back(std::move(req));
        }
    }

    if (raw.contains("usage") && raw["usage"].is_object()) {
        out.prompt_tokens = raw["usage"].value("prompt_tokens", 0);
        out.completion_tokens = raw["usage"].value("completion_tokens", 0);
    }
    out.estimated_cost_usd = estimate_cost_usd(out.prompt_tokens, out.completion_tokens);
    return out;
}

}  // namespace rca::llm
