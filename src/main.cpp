#include <spdlog/spdlog.h>

#include <exception>
#include <iostream>
#include <string_view>

#include "rca/config/config.hpp"
#include "rca/db/pg_client.hpp"
#include "rca/redis/redis_client.hpp"

namespace {

void print_usage(std::string_view prog) {
    std::cout << "Usage: " << prog << " [--health-check | --help]\n"
              << "  --health-check   Verify PostgreSQL 16 schema and Redis 7 connectivity\n"
              << "  --help           Show this help message\n";
}

int run_health_check() {
    const auto cfg = rca::config::AppConfig::load();

    rca::db::PgClient pg(cfg.postgres);
    if (!pg.ping()) {
        spdlog::error("PostgreSQL ping failed");
        return 1;
    }
    spdlog::info("PostgreSQL ping OK ({}:{}/{})",
                 cfg.postgres.host, cfg.postgres.port, cfg.postgres.database);

    const auto schema = pg.verify_schema();
    if (!schema.all_present) {
        spdlog::error("PostgreSQL schema incomplete; missing {} table(s)",
                      schema.missing_tables.size());
        for (const auto& t : schema.missing_tables) {
            spdlog::error("  missing table: {}", t);
        }
        return 1;
    }
    spdlog::info("PostgreSQL schema OK ({}/{} core tables present)",
                 rca::db::PgClient::expected_tables().size(),
                 rca::db::PgClient::expected_tables().size());

    rca::redis::RedisClient redis(cfg.redis);
    if (!redis.ping()) {
        spdlog::error("Redis PING failed");
        return 1;
    }
    if (!redis.smoke_stream_roundtrip()) {
        spdlog::error("Redis Streams roundtrip failed");
        return 1;
    }
    spdlog::info("Redis PING + Streams OK ({}:{})", cfg.redis.host, cfg.redis.port);
    return 0;
}

}  // namespace

int main(int argc, char* argv[]) {
    try {
        if (argc < 2) {
            print_usage(argv[0]);
            return 0;
        }
        const std::string_view arg(argv[1]);
        if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            return 0;
        }
        if (arg == "--health-check") {
            return run_health_check();
        }
        spdlog::error("Unknown option: {}", arg);
        print_usage(argv[0]);
        return 2;
    } catch (const std::exception& ex) {
        spdlog::error("Fatal error: {}", ex.what());
        return 1;
    }
}
