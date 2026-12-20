#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>

#include "rca/config/config.hpp"
#include "rca/db/pg_client.hpp"
#include "rca/db/telemetry_repo.hpp"
#include "rca/ingest/bundle_loader.hpp"
#include "rca/ingest/stream_ingestor.hpp"
#include "rca/redis/redis_client.hpp"

namespace {

TEST(IntegrationIngestQueryTest, SyntheticBundleStreamsClusterPersistAndQuery) {
    const std::filesystem::path bundle_dir = "data/synthetic/01_db_pool_exhaustion";
    if (!std::filesystem::exists(bundle_dir / "incident.json")) {
        GTEST_SKIP() << "Synthetic bundle not generated at " << bundle_dir;
    }

    const auto cfg = rca::config::AppConfig::load();
    rca::db::PgClient pg(cfg.postgres);
    rca::db::TelemetryRepo repo(pg);
    rca::redis::RedisClient redis(cfg.redis);
    rca::ingest::StreamIngestor ingestor(redis, repo);

    const auto bundle = rca::ingest::BundleLoader::load_directory(bundle_dir);
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::string stream_key = "rca:test:ingest:01:" + std::to_string(nonce);

    const auto stats = ingestor.ingest_bundle(bundle, stream_key, "test_workers", "test-1");
    EXPECT_EQ(stats.raw_log_count, 1260);
    EXPECT_GE(stats.cluster_count, 10);
    EXPECT_LE(stats.cluster_count, 20);
    EXPECT_GT(stats.compression_ratio, 50.0);

    // Idempotent re-ingestion on a second ephemeral stream
    const std::string stream_key_2 = "rca:test:ingest:01:replay:" + std::to_string(nonce);
    const auto stats_replay = ingestor.ingest_bundle(bundle, stream_key_2, "test_workers", "test-1");
    EXPECT_EQ(stats_replay.raw_log_count, stats.raw_log_count);
    EXPECT_EQ(stats_replay.cluster_count, stats.cluster_count);

    static_cast<void>(redis.del_key(stream_key));
    static_cast<void>(redis.del_key(stream_key_2));

    // Query Layer & Latency Verification (< 100ms per query)
    using Clock = std::chrono::steady_clock;

    const auto t0 = Clock::now();
    const auto clusters = repo.get_top_log_clusters(bundle.incident.incident_id, 20);
    const auto q1_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count();
    ASSERT_FALSE(clusters.empty());
    EXPECT_EQ(clusters[0].service, "order-service");
    EXPECT_EQ(clusters[0].severity, "ERROR");
    EXPECT_LT(q1_ms, 100);

    const auto t1 = Clock::now();
    rca::core::LogSearchQuery lq;
    lq.incident_id = bundle.incident.incident_id;
    lq.service = "order-service";
    lq.severity = "ERROR";
    lq.query = "HikariPool";
    lq.limit = 10;
    const auto found_logs = repo.search_logs(lq);
    const auto q2_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t1).count();
    EXPECT_EQ(found_logs.size(), 10U);
    EXPECT_LT(q2_ms, 100);

    const auto t2 = Clock::now();
    rca::core::MetricQuery mq;
    mq.incident_id = bundle.incident.incident_id;
    mq.service = "order-service";
    mq.only_anomalies = true;
    const auto mw_list = repo.query_metrics(mq);
    const auto q3_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t2).count();
    ASSERT_FALSE(mw_list.empty());
    EXPECT_TRUE(mw_list[0].any_anomaly);
    EXPECT_LT(q3_ms, 100);

    const auto t3 = Clock::now();
    rca::core::TraceSearchQuery tq;
    tq.incident_id = bundle.incident.incident_id;
    tq.service = "order-service";
    tq.limit = 5;
    const auto err_traces = repo.list_error_traces(tq);
    ASSERT_FALSE(err_traces.empty());
    const auto spans = repo.get_trace(bundle.incident.incident_id, err_traces[0].trace_id);
    const auto q4_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t3).count();
    EXPECT_GE(spans.size(), 2U);
    EXPECT_LT(q4_ms, 100);

    rca::core::DeployQuery dq;
    dq.incident_id = bundle.incident.incident_id;
    const auto deploys = repo.get_recent_deploys(dq);
    EXPECT_EQ(deploys.size(), 1U);
}

TEST(IntegrationIngestQueryTest, RedisTokenBucketRateLimiterEnforcesCapacity) {
    const auto cfg = rca::config::AppConfig::load();
    rca::redis::RedisClient redis(cfg.redis);

    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::string bucket = "rca:test:ratelimit:" + std::to_string(nonce);

    EXPECT_TRUE(redis.allow_rate_limit(bucket, 3, 0.1));
    EXPECT_TRUE(redis.allow_rate_limit(bucket, 3, 0.1));
    EXPECT_TRUE(redis.allow_rate_limit(bucket, 3, 0.1));
    EXPECT_FALSE(redis.allow_rate_limit(bucket, 3, 0.1));

    static_cast<void>(redis.del_key(bucket));
}

}  // namespace
