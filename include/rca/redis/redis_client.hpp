#pragma once

#include <memory>
#include <string>

#include "rca/config/config.hpp"

struct redisContext;

namespace rca::redis {

/// RAII Redis 7 client wrapper built on hiredis.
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

private:
    struct ContextDeleter {
        void operator()(redisContext* ctx) const noexcept;
    };

    config::RedisConfig config_;
    std::unique_ptr<redisContext, ContextDeleter> ctx_;
};

}  // namespace rca::redis
