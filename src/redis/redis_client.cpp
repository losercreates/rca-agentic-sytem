#include "rca/redis/redis_client.hpp"

#include <hiredis/hiredis.h>

#include <chrono>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/time.h>
#include <utility>
#include <vector>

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

ReplyPtr exec_argv(redisContext* ctx, const std::vector<std::string>& args) {
    std::vector<const char*> argv;
    std::vector<std::size_t> argvlen;
    argv.reserve(args.size());
    argvlen.reserve(args.size());
    for (const auto& a : args) {
        argv.push_back(a.data());
        argvlen.push_back(a.size());
    }
    auto* raw = static_cast<redisReply*>(
        redisCommandArgv(ctx, static_cast<int>(argv.size()), argv.data(), argvlen.data()));
    return ReplyPtr(raw);
}

std::vector<std::string> build_xadd_args(
    const std::string& stream,
    const std::vector<std::pair<std::string, std::string>>& fields,
    std::optional<std::size_t> approx_maxlen,
    const std::string& id) {
    std::vector<std::string> args;
    args.reserve(4 + fields.size() * 2 + (approx_maxlen ? 3 : 0));
    args.emplace_back("XADD");
    args.push_back(stream);
    if (approx_maxlen.has_value()) {
        args.emplace_back("MAXLEN");
        args.emplace_back("~");
        args.push_back(std::to_string(*approx_maxlen));
    }
    args.push_back(id);
    for (const auto& [k, v] : fields) {
        args.push_back(k);
        args.push_back(v);
    }
    return args;
}

}  // namespace

std::optional<std::string> StreamEntry::get_field(const std::string& key) const {
    for (const auto& [k, v] : fields) {
        if (k == key) {
            return v;
        }
    }
    return std::nullopt;
}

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
        const auto auth_reply = exec_argv(ctx_.get(), {"AUTH", config_.password});
        if (!auth_reply || auth_reply->type == REDIS_REPLY_ERROR) {
            ctx_.reset();
            throw std::runtime_error("Redis authentication failed");
        }
    }
}

bool RedisClient::ping() {
    connect();
    const auto reply = exec_argv(ctx_.get(), {"PING"});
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

    const auto id = xadd(key, {{"status", "ok"}}, std::nullopt);
    if (id.empty()) {
        return false;
    }
    const bool has_entry = xlen(key) == 1;
    const bool deleted = del_key(key);
    return has_entry && deleted;
}

std::string RedisClient::xadd(const std::string& stream,
                              const std::vector<std::pair<std::string, std::string>>& fields,
                              std::optional<std::size_t> approx_maxlen,
                              const std::string& id) {
    if (fields.empty()) {
        throw std::invalid_argument("XADD requires at least one field-value pair");
    }
    connect();
    const auto args = build_xadd_args(stream, fields, approx_maxlen, id);
    const auto reply = exec_argv(ctx_.get(), args);
    if (!reply || reply->type == REDIS_REPLY_ERROR) {
        throw std::runtime_error("Redis XADD failed: " +
                                 std::string(reply && reply->str ? reply->str : "null reply"));
    }
    if (reply->type != REDIS_REPLY_STRING || reply->str == nullptr) {
        throw std::runtime_error("Unexpected Redis XADD reply type");
    }
    return std::string(reply->str, reply->len);
}

std::vector<std::string> RedisClient::xadd_batch(
    const std::string& stream,
    const std::vector<std::vector<std::pair<std::string, std::string>>>& entries,
    std::optional<std::size_t> approx_maxlen) {
    std::vector<std::string> ids;
    if (entries.empty()) {
        return ids;
    }
    connect();
    ids.reserve(entries.size());

    for (const auto& fields : entries) {
        if (fields.empty()) {
            throw std::invalid_argument("XADD entry requires at least one field-value pair");
        }
        const auto args = build_xadd_args(stream, fields, approx_maxlen, "*");
        std::vector<const char*> argv;
        std::vector<std::size_t> argvlen;
        argv.reserve(args.size());
        argvlen.reserve(args.size());
        for (const auto& a : args) {
            argv.push_back(a.data());
            argvlen.push_back(a.size());
        }
        if (redisAppendCommandArgv(ctx_.get(), static_cast<int>(argv.size()), argv.data(),
                                   argvlen.data()) != REDIS_OK) {
            throw std::runtime_error("Redis pipeline append failed for XADD");
        }
    }

    for (std::size_t i = 0; i < entries.size(); ++i) {
        void* raw = nullptr;
        if (redisGetReply(ctx_.get(), &raw) != REDIS_OK || raw == nullptr) {
            throw std::runtime_error("Redis pipeline getReply failed for XADD");
        }
        ReplyPtr reply(static_cast<redisReply*>(raw));
        if (reply->type == REDIS_REPLY_ERROR || reply->type != REDIS_REPLY_STRING ||
            reply->str == nullptr) {
            throw std::runtime_error("Redis pipelined XADD error: " +
                                     std::string(reply->str ? reply->str : "invalid reply"));
        }
        ids.emplace_back(reply->str, reply->len);
    }
    return ids;
}

bool RedisClient::xgroup_create_mkstream(const std::string& stream,
                                         const std::string& group,
                                         const std::string& start_id) {
    connect();
    const auto reply =
        exec_argv(ctx_.get(), {"XGROUP", "CREATE", stream, group, start_id, "MKSTREAM"});
    if (!reply) {
        throw std::runtime_error("Redis XGROUP CREATE returned null reply");
    }
    if (reply->type == REDIS_REPLY_ERROR && reply->str != nullptr) {
        if (std::string_view(reply->str).find("BUSYGROUP") != std::string_view::npos) {
            return true;
        }
        throw std::runtime_error(std::string("Redis XGROUP CREATE failed: ") + reply->str);
    }
    return true;
}

std::vector<StreamEntry> RedisClient::xreadgroup(const std::string& stream,
                                                 const std::string& group,
                                                 const std::string& consumer,
                                                 int count,
                                                 int block_ms,
                                                 const std::string& id) {
    connect();
    std::vector<std::string> args = {
        "XREADGROUP", "GROUP", group, consumer, "COUNT", std::to_string(count),
    };
    if (block_ms >= 0) {
        args.emplace_back("BLOCK");
        args.push_back(std::to_string(block_ms));
    }
    args.emplace_back("STREAMS");
    args.push_back(stream);
    args.push_back(id);

    const auto reply = exec_argv(ctx_.get(), args);
    if (!reply) {
        throw std::runtime_error("Redis XREADGROUP returned null reply");
    }
    if (reply->type == REDIS_REPLY_ERROR) {
        throw std::runtime_error("Redis XREADGROUP failed: " +
                                 std::string(reply->str ? reply->str : "unknown error"));
    }

    std::vector<StreamEntry> out;
    if (reply->type == REDIS_REPLY_NIL || reply->type != REDIS_REPLY_ARRAY) {
        return out;
    }

    // Reply shape: [ [ stream_name, [ [id, [k1, v1, k2, v2, ...]], ... ] ] ]
    for (std::size_t s = 0; s < reply->elements; ++s) {
        const redisReply* stream_arr = reply->element[s];
        if (!stream_arr || stream_arr->type != REDIS_REPLY_ARRAY || stream_arr->elements < 2) {
            continue;
        }
        const redisReply* msg_list = stream_arr->element[1];
        if (!msg_list || msg_list->type != REDIS_REPLY_ARRAY) {
            continue;
        }
        out.reserve(out.size() + msg_list->elements);
        for (std::size_t m = 0; m < msg_list->elements; ++m) {
            const redisReply* msg = msg_list->element[m];
            if (!msg || msg->type != REDIS_REPLY_ARRAY || msg->elements < 2) {
                continue;
            }
            const redisReply* id_reply = msg->element[0];
            const redisReply* kv_reply = msg->element[1];
            if (!id_reply || id_reply->type != REDIS_REPLY_STRING || !kv_reply ||
                kv_reply->type != REDIS_REPLY_ARRAY) {
                continue;
            }
            StreamEntry entry;
            entry.id.assign(id_reply->str, id_reply->len);
            for (std::size_t k = 0; k + 1 < kv_reply->elements; k += 2) {
                const redisReply* key_r = kv_reply->element[k];
                const redisReply* val_r = kv_reply->element[k + 1];
                if (key_r && val_r && key_r->str && val_r->str) {
                    entry.fields.emplace_back(std::string(key_r->str, key_r->len),
                                              std::string(val_r->str, val_r->len));
                }
            }
            out.push_back(std::move(entry));
        }
    }
    return out;
}

int RedisClient::xack(const std::string& stream,
                      const std::string& group,
                      const std::vector<std::string>& ids) {
    if (ids.empty()) {
        return 0;
    }
    connect();
    std::vector<std::string> args = {"XACK", stream, group};
    args.insert(args.end(), ids.begin(), ids.end());
    const auto reply = exec_argv(ctx_.get(), args);
    if (!reply || reply->type != REDIS_REPLY_INTEGER) {
        return 0;
    }
    return static_cast<int>(reply->integer);
}

long long RedisClient::xlen(const std::string& stream) {
    connect();
    const auto reply = exec_argv(ctx_.get(), {"XLEN", stream});
    if (!reply || reply->type != REDIS_REPLY_INTEGER) {
        return 0;
    }
    return reply->integer;
}

bool RedisClient::del_key(const std::string& key) {
    connect();
    const auto reply = exec_argv(ctx_.get(), {"DEL", key});
    return reply && reply->type == REDIS_REPLY_INTEGER && reply->integer >= 0;
}

bool RedisClient::allow_rate_limit(const std::string& bucket_key,
                                   int capacity,
                                   double refill_per_sec) {
    if (capacity <= 0 || refill_per_sec <= 0.0) {
        throw std::invalid_argument("Rate limit capacity and refill rate must be > 0");
    }
    connect();

    static constexpr const char* kLuaTokenBucket = R"lua(
local key = KEYS[1]
local capacity = tonumber(ARGV[1])
local refill = tonumber(ARGV[2])
local now_ms = tonumber(ARGV[3])

local data = redis.call('HMGET', key, 'tokens', 'ts')
local tokens = tonumber(data[1])
local last_ts = tonumber(data[2])

if tokens == nil or last_ts == nil then
    tokens = capacity
    last_ts = now_ms
else
    local elapsed = math.max(0, now_ms - last_ts) / 1000.0
    tokens = math.min(capacity, tokens + elapsed * refill)
    last_ts = now_ms
end

local allowed = 0
if tokens >= 1.0 then
    tokens = tokens - 1.0
    allowed = 1
end

redis.call('HSET', key, 'tokens', tokens, 'ts', last_ts)
local ttl_ms = math.ceil((capacity / refill) * 1000.0) + 1000
redis.call('PEXPIRE', key, ttl_ms)
return allowed
)lua";

    const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count();

    const auto reply = exec_argv(ctx_.get(),
                                 {"EVAL", kLuaTokenBucket, "1", bucket_key,
                                  std::to_string(capacity), std::to_string(refill_per_sec),
                                  std::to_string(now_ms)});
    if (!reply || reply->type == REDIS_REPLY_ERROR) {
        throw std::runtime_error("Redis rate limiter EVAL failed: " +
                                 std::string(reply && reply->str ? reply->str : "null reply"));
    }
    return reply->type == REDIS_REPLY_INTEGER && reply->integer == 1;
}

}  // namespace rca::redis
