#include <gtest/gtest.h>

#include "rca/config/config.hpp"
#include "rca/db/pg_client.hpp"
#include "rca/redis/redis_client.hpp"

namespace {

TEST(SmokeConnectivityTest, PostgresPingAndSchemaPresent) {
    const auto cfg = rca::config::AppConfig::load();
    rca::db::PgClient pg(cfg.postgres);

    ASSERT_TRUE(pg.ping()) << "PostgreSQL SELECT 1 failed";

    const auto schema = pg.verify_schema();
    EXPECT_TRUE(schema.all_present) << "Missing tables in public schema";
    EXPECT_TRUE(schema.missing_tables.empty());
}

TEST(SmokeConnectivityTest, RedisPingAndStreamsRoundtrip) {
    const auto cfg = rca::config::AppConfig::load();
    rca::redis::RedisClient redis(cfg.redis);

    ASSERT_TRUE(redis.ping()) << "Redis PING did not return PONG";
    ASSERT_TRUE(redis.smoke_stream_roundtrip()) << "Redis Streams XADD/XLEN/DEL smoke test failed";
}

}  // namespace
