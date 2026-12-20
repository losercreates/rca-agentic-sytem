#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "rca/config/config.hpp"

struct redisContext;

namespace rca::redis {

struct StreamEntry {
    std::string id;
    std::vector<std::pair<std::string, std::string>> fields;

    [[nodiscard]] std::optional<std::string> get_field(const std::string& key) const;
};

/// RAII Redis 7 client wrapper built on hiredis (using binary-safe redisCommandArgv).
class RedisClient {
public:
    explicit RedisClient(config::RedisConfig config);
    ~RedisClient();

    RedisClient(const RedisClient&) = delete;
    RedisClient& operator=(const RedisClient&) = delete;
    RedisClient(RedisClient&&) noexcept;
    RedisClient& operator=(RedisClient&&) noexcept;

    /// Connects with bounded timeout and authenticates if password is set.
    void connect();

    /// Executes PING and verifies PONG response.
    [[nodiscard]] bool ping();

    /// Verifies Redis Streams support via ephemeral XADD + XLEN + DEL roundtrip.
    [[nodiscard]] bool smoke_stream_roundtrip();

    /// Appends a single entry to a Redis Stream with optional approximate MAXLEN cap.
    [[nodiscard]] std::string xadd(
        const std::string& stream,
        const std::vector<std::pair<std::string, std::string>>& fields,
        std::optional<std::size_t> approx_maxlen = 10000,
        const std::string& id = "*");

    /// Pipelines a batch of XADD commands for high-throughput stream publishing.
    [[nodiscard]] std::vector<std::string> xadd_batch(
        const std::string& stream,
        const std::vector<std::vector<std::pair<std::string, std::string>>>& entries,
        std::optional<std::size_t> approx_maxlen = 10000);

    /// Creates a consumer group (with MKSTREAM); returns true if created or already exists (BUSYGROUP).
    bool xgroup_create_mkstream(const std::string& stream,
                                const std::string& group,
                                const std::string& start_id = "0");

    /// Reads entries from a consumer group via XREADGROUP.
    [[nodiscard]] std::vector<StreamEntry> xreadgroup(const std::string& stream,
                                                      const std::string& group,
                                                      const std::string& consumer,
                                                      int count = 256,
                                                      int block_ms = 500,
                                                      const std::string& id = ">");

    /// Acknowledges processed entry IDs via XACK. Returns number of acknowledged entries.
    int xack(const std::string& stream,
             const std::string& group,
             const std::vector<std::string>& ids);

    /// Returns XLEN of a stream (0 if missing).
    [[nodiscard]] long long xlen(const std::string& stream);

    /// Deletes a key via DEL. Returns true if deleted.
    bool del_key(const std::string& key);

    /// Atomic token-bucket rate limiter backed by Redis Lua EVAL.
    [[nodiscard]] bool allow_rate_limit(const std::string& bucket_key,
                                        int capacity,
                                        double refill_per_sec);

private:
    struct ContextDeleter {
        void operator()(redisContext* ctx) const noexcept;
    };

    config::RedisConfig config_;
    std::unique_ptr<redisContext, ContextDeleter> ctx_;
};

}  // namespace rca::redis
