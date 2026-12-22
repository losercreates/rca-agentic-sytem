#include "rca/config/config.hpp"

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>

namespace rca::config {
namespace {

std::string trim(const std::string& s) {
    const auto start = s.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) {
        return "";
    }
    const auto end = s.find_last_not_of(" \t\r\n");
    return s.substr(start, end - start + 1);
}

std::string strip_quotes(const std::string& s) {
    if (s.size() >= 2 &&
        ((s.front() == '"' && s.back() == '"') || (s.front() == '\'' && s.back() == '\''))) {
        return s.substr(1, s.size() - 2);
    }
    return s;
}

std::unordered_map<std::string, std::string> parse_dotenv(const std::filesystem::path& path) {
    std::unordered_map<std::string, std::string> values;
    std::ifstream in(path);
    if (!in.is_open()) {
        return values;
    }

    std::string line;
    while (std::getline(in, line)) {
        const auto trimmed = trim(line);
        if (trimmed.empty() || trimmed.front() == '#') {
            continue;
        }
        const auto eq_pos = trimmed.find('=');
        if (eq_pos == std::string::npos || eq_pos == 0) {
            continue;
        }
        auto key = trim(trimmed.substr(0, eq_pos));
        if (key.rfind("export ", 0) == 0) {
            key = trim(key.substr(7));
        }
        auto val = strip_quotes(trim(trimmed.substr(eq_pos + 1)));
        values.emplace(std::move(key), std::move(val));
    }
    return values;
}

std::string get_setting(const std::unordered_map<std::string, std::string>& dotenv,
                        const char* key,
                        const std::string& default_val = "") {
    if (const char* env = std::getenv(key); env != nullptr) {
        return std::string(env);
    }
    if (const auto it = dotenv.find(key); it != dotenv.end()) {
        return it->second;
    }
    return default_val;
}

std::uint16_t parse_port(const std::string& raw, const char* key) {
    if (raw.empty()) {
        throw std::invalid_argument(std::string("Empty port for ") + key);
    }
    int parsed = 0;
    try {
        std::size_t idx = 0;
        parsed = std::stoi(raw, &idx);
        if (idx != raw.size()) {
            throw std::invalid_argument("trailing characters");
        }
    } catch (const std::exception&) {
        throw std::invalid_argument(std::string("Invalid port value for ") + key);
    }
    if (parsed < 1 || parsed > 65535) {
        throw std::out_of_range(std::string("Port out of range [1, 65535] for ") + key);
    }
    return static_cast<std::uint16_t>(parsed);
}

int parse_positive_int(const std::string& raw, const char* key) {
    int parsed = 0;
    try {
        std::size_t idx = 0;
        parsed = std::stoi(raw, &idx);
        if (idx != raw.size() || parsed <= 0) {
            throw std::invalid_argument("must be > 0");
        }
    } catch (const std::exception&) {
        throw std::invalid_argument(std::string("Invalid positive integer for ") + key);
    }
    return parsed;
}

double parse_positive_double(const std::string& raw, const char* key) {
    double parsed = 0.0;
    try {
        std::size_t idx = 0;
        parsed = std::stod(raw, &idx);
        if (idx != raw.size() || parsed <= 0.0) {
            throw std::invalid_argument("must be > 0");
        }
    } catch (const std::exception&) {
        throw std::invalid_argument(std::string("Invalid positive number for ") + key);
    }
    return parsed;
}

double parse_non_negative_double(const std::string& raw, const char* key) {
    double parsed = 0.0;
    try {
        std::size_t idx = 0;
        parsed = std::stod(raw, &idx);
        if (idx != raw.size() || parsed < 0.0) {
            throw std::invalid_argument("must be >= 0");
        }
    } catch (const std::exception&) {
        throw std::invalid_argument(std::string("Invalid non-negative number for ") + key);
    }
    return parsed;
}

int parse_non_negative_int(const std::string& raw, const char* key) {
    int parsed = 0;
    try {
        std::size_t idx = 0;
        parsed = std::stoi(raw, &idx);
        if (idx != raw.size() || parsed < 0) {
            throw std::invalid_argument("must be >= 0");
        }
    } catch (const std::exception&) {
        throw std::invalid_argument(std::string("Invalid non-negative integer for ") + key);
    }
    return parsed;
}

std::string quote_conn_val(const std::string& val) {
    std::string out = "'";
    for (char c : val) {
        if (c == '\\' || c == '\'') {
            out.push_back('\\');
        }
        out.push_back(c);
    }
    out.push_back('\'');
    return out;
}

}  // namespace

std::string PostgresConfig::connection_string() const {
    std::ostringstream oss;
    oss << "host=" << quote_conn_val(host)
        << " port=" << port
        << " dbname=" << quote_conn_val(database)
        << " user=" << quote_conn_val(user);
    if (!password.empty()) {
        oss << " password=" << quote_conn_val(password);
    }
    oss << " connect_timeout=5";
    return oss.str();
}

AppConfig AppConfig::load(const std::optional<std::filesystem::path>& dotenv_path) {
    std::unordered_map<std::string, std::string> dotenv;
    if (dotenv_path.has_value()) {
        dotenv = parse_dotenv(*dotenv_path);
    } else if (std::filesystem::exists(".env")) {
        dotenv = parse_dotenv(".env");
    }

    AppConfig cfg;
    cfg.postgres.host = get_setting(dotenv, "PGHOST", "127.0.0.1");
    cfg.postgres.port = parse_port(get_setting(dotenv, "PGPORT", "5432"), "PGPORT");
    cfg.postgres.database = get_setting(dotenv, "PGDATABASE", "rca_engine");
    cfg.postgres.user = get_setting(dotenv, "PGUSER", "rca_app");
    cfg.postgres.password = get_setting(dotenv, "PGPASSWORD", "");

    if (cfg.postgres.host.empty() || cfg.postgres.database.empty() || cfg.postgres.user.empty()) {
        throw std::invalid_argument("Postgres host, database, and user must be non-empty");
    }

    cfg.redis.host = get_setting(dotenv, "REDIS_HOST", "127.0.0.1");
    cfg.redis.port = parse_port(get_setting(dotenv, "REDIS_PORT", "6379"), "REDIS_PORT");
    cfg.redis.password = get_setting(dotenv, "REDIS_PASSWORD", "");
    cfg.redis.connect_timeout_ms =
        parse_positive_int(get_setting(dotenv, "REDIS_CONNECT_TIMEOUT_MS", "2000"),
                           "REDIS_CONNECT_TIMEOUT_MS");

    if (cfg.redis.host.empty()) {
        throw std::invalid_argument("Redis host must be non-empty");
    }

    cfg.llm.provider = get_setting(dotenv, "LLM_PROVIDER", "openrouter");
    cfg.llm.base_url = get_setting(dotenv, "LLM_BASE_URL", "https://openrouter.ai/api/v1");
    cfg.llm.api_key = get_setting(dotenv, "LLM_API_KEY", "");
    cfg.llm.model = get_setting(dotenv, "LLM_MODEL", "google/gemini-3.8-flash");
    cfg.llm.max_tool_calls =
        parse_positive_int(get_setting(dotenv, "LLM_MAX_TOOL_CALLS", "6"), "LLM_MAX_TOOL_CALLS");
    cfg.llm.max_tokens_per_incident = parse_positive_int(
        get_setting(dotenv, "LLM_MAX_TOKENS_PER_INCIDENT", "48000"), "LLM_MAX_TOKENS_PER_INCIDENT");
    cfg.llm.max_cost_usd_per_incident = parse_positive_double(
        get_setting(dotenv, "LLM_MAX_COST_USD_PER_INCIDENT", "0.05"),
        "LLM_MAX_COST_USD_PER_INCIDENT");
    cfg.llm.http_timeout_ms = parse_positive_int(
        get_setting(dotenv, "LLM_HTTP_TIMEOUT_MS", "45000"), "LLM_HTTP_TIMEOUT_MS");
    cfg.llm.max_http_retries = parse_non_negative_int(
        get_setting(dotenv, "LLM_MAX_HTTP_RETRIES", "3"), "LLM_MAX_HTTP_RETRIES");
    cfg.llm.rate_limit_rps = parse_positive_double(
        get_setting(dotenv, "LLM_RATE_LIMIT_RPS", "2.0"), "LLM_RATE_LIMIT_RPS");
    cfg.llm.input_cost_per_1m_usd = parse_non_negative_double(
        get_setting(dotenv, "LLM_INPUT_COST_PER_1M_USD", "0.15"), "LLM_INPUT_COST_PER_1M_USD");
    cfg.llm.output_cost_per_1m_usd = parse_non_negative_double(
        get_setting(dotenv, "LLM_OUTPUT_COST_PER_1M_USD", "0.60"), "LLM_OUTPUT_COST_PER_1M_USD");

    return cfg;
}

}  // namespace rca::config
