#include <gtest/gtest.h>

#include <string>

#include "rca/api/replay_server.hpp"

namespace {

rca::api::ReplayBackend make_stub_backend() {
    rca::api::ReplayBackend b;
    b.health = []() { return nlohmann::json{{"status", "ok"}, {"postgres", true}, {"redis", true}}; };
    b.list_incidents = [](const std::optional<std::string>&) {
        return nlohmann::json::array({{{"incident_id", "inc_01"}}});
    };
    b.get_incident_detail = [](const std::string& id) -> std::optional<nlohmann::json> {
        if (id == "inc_01") return nlohmann::json{{"incident_id", "inc_01"}};
        return std::nullopt;
    };
    b.get_evidence = [](const std::string& inc, const std::string& ev) -> std::optional<nlohmann::json> {
        if (inc == "inc_01" && ev == "log_01_00001") {
            return nlohmann::json{{"type", "log"}, {"evidence_id", ev}};
        }
        return std::nullopt;
    };
    b.get_trace = [](const std::string&, const std::string&) -> std::optional<nlohmann::json> {
        return std::nullopt;
    };
    b.get_benchmark = []() -> std::optional<nlohmann::json> {
        return nlohmann::json{{"suites", nlohmann::json::object()}};
    };
    return b;
}

bool has_header(const rca::api::HttpApiResponse& resp,
                const std::string& key,
                const std::string& val) {
    for (const auto& [k, v] : resp.headers) {
        if (k == key && v == val) return true;
    }
    return false;
}

TEST(ReplayApiTest, EnforcesReadOnlyMethodsAndSecurityHeaders) {
    rca::api::ReplayRouter router(make_stub_backend());

    const auto post_resp = router.handle_request("POST", "/api/incidents", "http://127.0.0.1:5173");
    EXPECT_EQ(post_resp.status, 405);
    EXPECT_TRUE(has_header(post_resp, "Allow", "GET, OPTIONS"));
    EXPECT_TRUE(has_header(post_resp, "X-Content-Type-Options", "nosniff"));
    EXPECT_TRUE(has_header(post_resp, "X-Frame-Options", "DENY"));
    EXPECT_TRUE(has_header(post_resp, "Cache-Control", "no-store"));
    EXPECT_TRUE(has_header(post_resp, "Access-Control-Allow-Origin", "http://127.0.0.1:5173"));

    // Non-loopback origin must never be reflected
    const auto bad_origin = router.handle_request("GET", "/api/health", "https://evil.example");
    EXPECT_EQ(bad_origin.status, 200);
    for (const auto& [k, v] : bad_origin.headers) {
        EXPECT_NE(k, "Access-Control-Allow-Origin");
    }
}

TEST(ReplayApiTest, RejectsTraversalAndInvalidIds) {
    rca::api::ReplayRouter router(make_stub_backend());

    EXPECT_EQ(router.handle_request("GET", "/api/incidents/../etc/passwd").status, 400);
    EXPECT_EQ(router.handle_request("GET", "/api/incidents/%2e%2e/secret").status, 400);
    EXPECT_EQ(router.handle_request("GET", "/api/incidents/inc;DROP%20TABLE").status, 400);
    EXPECT_EQ(router.handle_request("GET", "/api/incidents/inc_01").status, 200);
    EXPECT_EQ(router.handle_request("GET", "/api/incidents/inc_01/evidence/log_01_00001").status, 200);
    EXPECT_EQ(router.handle_request("GET", "/api/incidents/inc_01/evidence/missing").status, 404);
}

}  // namespace
