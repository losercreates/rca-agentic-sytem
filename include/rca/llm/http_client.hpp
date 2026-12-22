#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace rca::llm {

struct HttpResponse {
    long status_code = 0;
    std::string body;
    std::optional<int> retry_after_seconds;
    std::string error_message;
};

/// Abstract HTTP JSON transport enabling deterministic mock injection in tests.
class HttpTransport {
public:
    virtual ~HttpTransport() = default;

    [[nodiscard]] virtual HttpResponse post_json(
        const std::string& url,
        const std::vector<std::pair<std::string, std::string>>& headers,
        const std::string& json_body,
        int timeout_ms) = 0;
};

/// Production HTTPS client backed by libcurl with strict TLS verification and bounded responses.
class CurlHttpClient final : public HttpTransport {
public:
    static constexpr std::size_t kMaxResponseBytes = 4ULL * 1024ULL * 1024ULL;

    CurlHttpClient();
    ~CurlHttpClient() override = default;

    [[nodiscard]] HttpResponse post_json(
        const std::string& url,
        const std::vector<std::pair<std::string, std::string>>& headers,
        const std::string& json_body,
        int timeout_ms) override;
};

}  // namespace rca::llm
