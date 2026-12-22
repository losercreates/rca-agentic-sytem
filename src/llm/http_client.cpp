#include "rca/llm/http_client.hpp"

#include <curl/curl.h>

#include <algorithm>
#include <cctype>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>

namespace rca::llm {
namespace {

std::once_flag g_curl_init_flag;

struct CurlDeleter {
    void operator()(CURL* c) const noexcept {
        if (c != nullptr) {
            curl_easy_cleanup(c);
        }
    }
};

struct SlistDeleter {
    void operator()(curl_slist* list) const noexcept {
        if (list != nullptr) {
            curl_slist_free_all(list);
        }
    }
};

struct WriteContext {
    std::string buffer;
    bool overflow = false;
};

std::size_t write_body_cb(char* ptr, std::size_t size, std::size_t nmemb, void* userdata) {
    const std::size_t total = size * nmemb;
    auto* ctx = static_cast<WriteContext*>(userdata);
    if (ctx->buffer.size() + total > CurlHttpClient::kMaxResponseBytes) {
        ctx->overflow = true;
        return 0;
    }
    ctx->buffer.append(ptr, total);
    return total;
}

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

std::size_t header_cb(char* buffer, std::size_t size, std::size_t nitems, void* userdata) {
    const std::size_t total = size * nitems;
    auto* retry_after = static_cast<std::optional<int>*>(userdata);
    const std::string_view line(buffer, total);
    const auto colon = line.find(':');
    if (colon == std::string_view::npos) {
        return total;
    }
    if (to_lower_ascii(line.substr(0, colon)) == "retry-after") {
        std::string val(line.substr(colon + 1));
        while (!val.empty() && std::isspace(static_cast<unsigned char>(val.front()))) {
            val.erase(val.begin());
        }
        while (!val.empty() && std::isspace(static_cast<unsigned char>(val.back()))) {
            val.pop_back();
        }
        try {
            std::size_t idx = 0;
            const int secs = std::stoi(val, &idx);
            if (idx == val.size() && secs >= 0) {
                *retry_after = std::min(secs, 60);
            }
        } catch (...) {
            // Ignore HTTP-date Retry-After values; exponential backoff handles fallback.
        }
    }
    return total;
}

bool is_allowed_url(std::string_view url) {
    if (url.rfind("https://", 0) == 0) {
        return true;
    }
    // Allow plain HTTP strictly on local loopback for mock/test harnesses.
    return url.rfind("http://127.0.0.1:", 0) == 0 ||
           url.rfind("http://127.0.0.1/", 0) == 0 ||
           url.rfind("http://localhost:", 0) == 0 ||
           url.rfind("http://localhost/", 0) == 0;
}

}  // namespace

CurlHttpClient::CurlHttpClient() {
    std::call_once(g_curl_init_flag, []() { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

HttpResponse CurlHttpClient::post_json(
    const std::string& url,
    const std::vector<std::pair<std::string, std::string>>& headers,
    const std::string& json_body,
    int timeout_ms) {
    if (!is_allowed_url(url)) {
        throw std::invalid_argument("LLM endpoint URL must use HTTPS (or loopback HTTP for tests)");
    }

    std::unique_ptr<CURL, CurlDeleter> curl(curl_easy_init());
    if (!curl) {
        return HttpResponse{0, "", std::nullopt, "curl_easy_init failed"};
    }

    curl_slist* raw_headers = nullptr;
    raw_headers = curl_slist_append(raw_headers, "Content-Type: application/json");
    for (const auto& [k, v] : headers) {
        const std::string line = k + ": " + v;
        raw_headers = curl_slist_append(raw_headers, line.c_str());
    }
    std::unique_ptr<curl_slist, SlistDeleter> header_list(raw_headers);

    WriteContext write_ctx;
    std::optional<int> retry_after;

    curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, header_list.get());
    curl_easy_setopt(curl.get(), CURLOPT_POST, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, json_body.data());
    curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDSIZE, static_cast<long>(json_body.size()));
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, write_body_cb);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &write_ctx);
    curl_easy_setopt(curl.get(), CURLOPT_HEADERFUNCTION, header_cb);
    curl_easy_setopt(curl.get(), CURLOPT_HEADERDATA, &retry_after);
    curl_easy_setopt(curl.get(), CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT_MS, 10000L);
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT_MS, static_cast<long>(std::max(1000, timeout_ms)));
    curl_easy_setopt(curl.get(), CURLOPT_USERAGENT, "rca-engine/0.1");

    const CURLcode rc = curl_easy_perform(curl.get());
    if (rc != CURLE_OK) {
        return HttpResponse{
            0, "", retry_after,
            write_ctx.overflow ? "Response exceeded 4MB safety cap" : curl_easy_strerror(rc)};
    }

    long status_code = 0;
    curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status_code);
    return HttpResponse{status_code, std::move(write_ctx.buffer), retry_after, ""};
}

}  // namespace rca::llm
