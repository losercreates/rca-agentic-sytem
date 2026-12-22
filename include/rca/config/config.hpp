#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace rca::config {

struct PostgresConfig {
    std::string host = "127.0.0.1";
    std::uint16_t port = 5432;
    std::string database = "rca_engine";
    std::string user = "rca_app";
    std::string password;

    /// Returns libpqxx connection string without logging secrets.
    [[nodiscard]] std::string connection_string() const;
};

struct RedisConfig {
    std::string host = "127.0.0.1";
    std::uint16_t port = 6379;
    std::string password;
    int connect_timeout_ms = 2000;
};

struct LlmBudgetConfig {
    std::string provider = "openrouter";
    std::string base_url = "https://openrouter.ai/api/v1";
    std::string api_key;
    std::string model = "google/gemini-3.8-flash";
    int max_tool_calls = 6;
    int max_tokens_per_incident = 48000;
    double max_cost_usd_per_incident = 0.05;
    int http_timeout_ms = 45000;
    int max_http_retries = 3;
    double rate_limit_rps = 2.0;
    double input_cost_per_1m_usd = 0.15;
    double output_cost_per_1m_usd = 0.60;
};

struct AppConfig {
    PostgresConfig postgres;
    RedisConfig redis;
    LlmBudgetConfig llm;

    /// Loads configuration from process environment, optionally reading a .env file first
    /// for keys not already set in the environment.
    [[nodiscard]] static AppConfig load(
        const std::optional<std::filesystem::path>& dotenv_path = std::nullopt);
};

}  // namespace rca::config
