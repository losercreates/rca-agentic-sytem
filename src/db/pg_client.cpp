#include "rca/db/pg_client.hpp"

#include <pqxx/pqxx>

#include <stdexcept>
#include <utility>

namespace rca::db {

PgClient::PgClient(config::PostgresConfig config) : config_(std::move(config)) {}
PgClient::~PgClient() = default;
PgClient::PgClient(PgClient&&) noexcept = default;
PgClient& PgClient::operator=(PgClient&&) noexcept = default;

void PgClient::connect() {
    if (conn_ && conn_->is_open()) {
        return;
    }
    try {
        conn_ = std::make_unique<pqxx::connection>(config_.connection_string());
        if (!conn_->is_open()) {
            throw std::runtime_error("PostgreSQL connection failed to open");
        }
    } catch (const std::exception&) {
        conn_.reset();
        throw std::runtime_error("Failed to connect to PostgreSQL at " + config_.host + ":" +
                                 std::to_string(config_.port));
    }
}

bool PgClient::ping() {
    connect();
    pqxx::read_transaction tx(*conn_);
    const auto res = tx.exec("SELECT 1");
    return !res.empty() && res[0][0].as<int>() == 1;
}

const std::vector<std::string>& PgClient::expected_tables() {
    static const std::vector<std::string> tables = {
        "incidents",
        "logs",
        "log_clusters",
        "metrics",
        "trace_spans",
        "deploys",
        "tool_calls",
        "rca_reports",
    };
    return tables;
}

SchemaStatus PgClient::verify_schema() {
    connect();
    pqxx::read_transaction tx(*conn_);
    SchemaStatus status;
    for (const auto& table : expected_tables()) {
        const auto res = tx.exec_params(
            "SELECT EXISTS ("
            "  SELECT 1 FROM information_schema.tables "
            "  WHERE table_schema = 'public' AND table_name = $1"
            ")",
            table);
        if (res.empty() || !res[0][0].as<bool>()) {
            status.missing_tables.push_back(table);
        }
    }
    status.all_present = status.missing_tables.empty();
    return status;
}

pqxx::connection& PgClient::raw_connection() {
    connect();
    return *conn_;
}

}  // namespace rca::db
