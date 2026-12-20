#pragma once

#include <string>

#include "rca/db/telemetry_repo.hpp"
#include "rca/ingest/bundle_loader.hpp"
#include "rca/ingest/drain_clusterer.hpp"
#include "rca/redis/redis_client.hpp"

namespace rca::ingest {

/// Publishes telemetry bundles to Redis Streams and consumes them via XREADGROUP,
/// running DrainClusterer before persisting into PostgreSQL 16.
class StreamIngestor {
public:
    StreamIngestor(redis::RedisClient& redis,
                   db::TelemetryRepo& repo,
                   DrainClusterer clusterer = DrainClusterer{});

    /// Returns the default stream key for an incident (`rca:ingest:<incident_id>`).
    [[nodiscard]] static std::string default_stream_key(const std::string& incident_id);

    /// Publishes an IncidentBundle into Redis Stream using pipelined XADD.
    long long publish_bundle(const IncidentBundle& bundle, const std::string& stream_key);

    /// Consumes all events from the stream group, runs DrainClusterer, persists to Postgres,
    /// and XACKs processed messages.
    [[nodiscard]] core::IngestionStats consume_and_persist(
        const std::string& stream_key,
        const std::string& group = "rca_workers",
        const std::string& consumer = "worker-1");

    /// Convenience helper: publish_bundle + consume_and_persist with full timing stats.
    [[nodiscard]] core::IngestionStats ingest_bundle(
        const IncidentBundle& bundle,
        const std::string& stream_key,
        const std::string& group = "rca_workers",
        const std::string& consumer = "worker-1");

private:
    redis::RedisClient& redis_;
    db::TelemetryRepo& repo_;
    DrainClusterer clusterer_;
};

}  // namespace rca::ingest
