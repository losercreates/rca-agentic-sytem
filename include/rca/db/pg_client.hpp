#pragma once

#include <memory>
#include <string>
#include <vector>

#include <pqxx/pqxx>

#include "rca/config/config.hpp"

namespace rca::db {

struct SchemaStatus {
    bool all_present = false;
    std::vector<std::string> missing_tables;
};

/// RAII PostgreSQL 16 client wrapper using parameterized libpqxx queries.
class PgClient {
public:
    explicit PgClient(config::PostgresConfig config);
    ~PgClient() = default;

    PgClient(const PgClient&) = delete;
    PgClient& operator=(const PgClient&) = delete;
    PgClient(PgClient&&) noexcept = default;
    PgClient& operator=(PgClient&&) noexcept = default;

    /// Opens connection if not already connected. Throws std::runtime_error on failure
    /// (without exposing credentials).
    void connect();

    /// Executes SELECT 1 health check.
    [[nodiscard]] bool ping();

    /// Verifies that all 8 core tables from 001_init.sql exist in public schema.
    [[nodiscard]] SchemaStatus verify_schema();

    /// Returns the list of core tables expected by the engine.
    [[nodiscard]] static const std::vector<std::string>& expected_tables();

    /// Access underlying connection for parameterized transactions in downstream phases.
    [[nodiscard]] pqxx::connection& raw_connection();

private:
    config::PostgresConfig config_;
    std::unique_ptr<pqxx::connection> conn_;
};

}  // namespace rca::db
