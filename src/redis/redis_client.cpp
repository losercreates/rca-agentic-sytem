#include "rca/redis/redis_client.hpp"

#include <hiredis/hiredis.h>

#include <chrono>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/time.h>
#include <utility>

namespace rca::redis {
namespace {

struct ReplyDeleter {
    void operator()(redisReply* reply) const noexcept {
        if (reply != nullptr) {
            freeReplyObject(reply);
        }
    }
};

using ReplyPtr = std::unique_ptr<redisReply, ReplyDeleter>;

}  // namespace

void RedisClient::ContextDeleter::operator()(redisContext* ctx) const noexcept {
    if (ctx != nullptr) {
        redisFree(ctx);
    }
}

RedisClient::RedisClient(config::RedisConfig config) : config_(std::move(config)) {}
RedisClient::~RedisClient() = default;
RedisClient::RedisClient(RedisClient&&) noexcept = default;
RedisClient& RedisClient::operator=(RedisClient&&) noexcept = default;

void RedisClient::connect() {
    if (ctx_ && ctx_->err == 0) {
        return;
    }

    timeval tv{};
    tv.tv_sec = config_.connect_timeout_ms / 1000;
    tv.tv_usec = static_cast<suseconds_t>((config_.connect_timeout_ms % 1000) * 1000);

    ctx_.reset(redisConnectWithTimeout(config_.host.c_str(), static_cast<int>(config_.port), tv));
    if (!ctx_ || ctx_->err != 0) {
        const std::string err = ctx_ ? ctx_->errstr : "allocation error";
        ctx_.reset();
        throw std::runtime_error("Failed to connect to Redis at " + config_.host + ":" +
                                 std::to_string(config_.port) + " (" + err + ")");
    }

    if (!config_.password.empty()) {
        ReplyPtr auth_reply(
            static_cast<redisReply*>(redisCommand(ctx_.get(), "AUTH %s", config_.password.c_str())));
        if (!auth_reply || auth_reply->type == REDIS_REPLY_ERROR) {
            ctx_.reset();
            throw std::runtime_error("Redis authentication failed");
        }
    }
}

bool RedisClient::ping() {
    connect();
    ReplyPtr reply(static_cast<redisReply*>(redisCommand(ctx_.get(), "PING")));
    if (!reply) {
        return false;
    }
    return (reply->type == REDIS_REPLY_STATUS || reply->type == REDIS_REPLY_STRING) &&
           reply->str != nullptr && std::string_view(reply->str) == "PONG";
}

bool RedisClient::smoke_stream_roundtrip() {
    connect();
    const auto now_ns = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::string key = "rca:smoke:health:" + std::to_string(now_ns);

    ReplyPtr add_reply(static_cast<redisReply*>(
        redisCommand(ctx_.get(), "XADD %s * status ok", key.c_str())));
    if (!add_reply || add_reply->type != REDIS_REPLY_STRING || add_reply->len == 0) {
        return false;
    }

    ReplyPtr len_reply(static_cast<redisReply*>(redisCommand(ctx_.get(), "XLEN %s", key.c_str())));
    const bool has_entry = len_reply && len_reply->type == REDIS_REPLY_INTEGER && len_reply->integer == 1;

    ReplyPtr del_reply(static_cast<redisReply*>(redisCommand(ctx_.get(), "DEL %s", key.c_str())));
    return has_entry && del_reply && del_reply->type == REDIS_REPLY_INTEGER;
}

}  // namespace rca::redis
