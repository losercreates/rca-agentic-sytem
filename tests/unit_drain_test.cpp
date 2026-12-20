#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "rca/core/types.hpp"
#include "rca/ingest/drain_clusterer.hpp"

namespace {

rca::core::LogRecord make_log(int idx,
                               const std::string& svc,
                               const std::string& sev,
                               const std::string& ts,
                               const std::string& msg) {
    rca::core::LogRecord r;
    r.log_id = "log_t_" + std::to_string(idx);
    r.incident_id = "inc_unit_drain";
    r.ts = ts;
    r.service = svc;
    r.severity = sev;
    r.message = msg;
    return r;
}

TEST(DrainClustererTest, CompressesNoisyLogsAndRanksFaultsFirst) {
    std::vector<rca::core::LogRecord> logs;
    int id = 1;

    for (int i = 0; i < 300; ++i) {
        logs.push_back(make_log(
            id++, "order-service", "INFO", "2026-01-15T10:05:00Z",
            "Order created order_id=ord-" + std::to_string(100000 + i) + " items=2 duration=" +
                std::to_string(10 + (i % 25)) + "ms"));
    }
    for (int i = 0; i < 200; ++i) {
        logs.push_back(make_log(
            id++, "api-gateway", "INFO", "2026-01-15T10:10:00Z",
            "Routed POST /api/v1/orders user_id=u-" + std::to_string(2000 + i) +
                " status=200 latency=" + std::to_string(15 + (i % 30)) + "ms"));
    }
    for (int i = 0; i < 40; ++i) {
        logs.push_back(make_log(
            id++, "notification-service", "WARN", "2026-01-15T10:12:00Z",
            "SMTP relay transient retry attempt=1 recipient_hash=ab12cd" + std::to_string(10 + i)));
    }
    for (int i = 0; i < 100; ++i) {
        logs.push_back(make_log(
            id++, "order-service", "ERROR", "2026-01-15T10:16:00Z",
            "HikariPool-1 - Connection is not available, request timed out after 5000ms (active=50/50, waiting=" +
                std::to_string(5 + (i % 20)) + ")"));
    }

    const rca::ingest::DrainClusterer drain;
    const auto clusters = drain.cluster("inc_unit_drain", logs);

    ASSERT_EQ(clusters.size(), 4U);
    EXPECT_EQ(clusters[0].service, "order-service");
    EXPECT_EQ(clusters[0].severity, "ERROR");
    EXPECT_EQ(clusters[0].occurrence_count, 100);
    EXPECT_NE(clusters[0].template_str.find("HikariPool-1"), std::string::npos);

    for (const auto& l : logs) {
        EXPECT_TRUE(l.cluster_id.has_value());
        EXPECT_TRUE(l.template_id.has_value());
    }
}

TEST(DrainClustererTest, IsolatesSameMessageAcrossServicesAndSeverities) {
    std::vector<rca::core::LogRecord> logs = {
        make_log(1, "auth-service", "INFO", "2026-01-15T10:00:00Z", "Upstream check status=200"),
        make_log(2, "auth-service", "ERROR", "2026-01-15T10:00:01Z", "Upstream check status=500"),
        make_log(3, "api-gateway", "ERROR", "2026-01-15T10:00:02Z", "Upstream check status=500"),
    };

    const rca::ingest::DrainClusterer drain;
    const auto clusters = drain.cluster("inc_iso", logs);

    EXPECT_EQ(clusters.size(), 3U);
}

TEST(DrainClustererTest, DeterministicClusterIdsAcrossRuns) {
    auto make_set = []() {
        return std::vector<rca::core::LogRecord>{
            make_log(1, "edge-proxy", "ERROR", "2026-01-15T10:15:00Z",
                     "Transport ECONNRESET on upstream link eth0: tcp_retransmits=22 packet_loss_pct=24.3"),
            make_log(2, "edge-proxy", "ERROR", "2026-01-15T10:15:05Z",
                     "Transport ECONNRESET on upstream link eth0: tcp_retransmits=31 packet_loss_pct=24.3"),
        };
    };

    const rca::ingest::DrainClusterer drain;
    auto logs_a = make_set();
    auto logs_b = make_set();
    const auto ca = drain.cluster("inc_det", logs_a);
    const auto cb = drain.cluster("inc_det", logs_b);

    ASSERT_EQ(ca.size(), 1U);
    ASSERT_EQ(cb.size(), 1U);
    EXPECT_EQ(ca[0].cluster_id, cb[0].cluster_id);
    EXPECT_EQ(ca[0].template_hash, cb[0].template_hash);
}

}  // namespace
