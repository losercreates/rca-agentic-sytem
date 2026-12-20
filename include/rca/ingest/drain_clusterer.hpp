#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "rca/core/types.hpp"

namespace rca::ingest {

struct DrainConfig {
    double sim_threshold = 0.50;
    std::size_t max_children = 100;
    std::size_t max_tokens_sample = 5;
};

/// Deterministic Drain-style log template extractor and anomaly scorer.
class DrainClusterer {
public:
    explicit DrainClusterer(DrainConfig config = {});

    /// Clusters raw logs by (service, severity, Drain prefix tree), tags each LogRecord
    /// with template_id & cluster_id, and returns clusters sorted by anomaly_score DESC.
    [[nodiscard]] std::vector<core::LogCluster> cluster(const std::string& incident_id,
                                                        std::vector<core::LogRecord>& logs) const;

    /// Computes SHA-256 hex digest using OpenSSL EVP.
    [[nodiscard]] static std::string sha256_hex(const std::string& input);

private:
    DrainConfig config_;
};

}  // namespace rca::ingest
