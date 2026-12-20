#pragma once

#include <filesystem>
#include <vector>

#include "rca/core/types.hpp"

namespace rca::ingest {

struct IncidentBundle {
    core::Incident incident;
    std::vector<core::LogRecord> logs;
    std::vector<core::MetricPoint> metrics;
    std::vector<core::TraceSpan> spans;
    std::vector<core::DeployEvent> deploys;
};

/// Loads and validates a telemetry bundle directory (incident.json, logs.jsonl, metrics.csv,
/// traces.jsonl, deploys.jsonl, optional ground_truth.json).
class BundleLoader {
public:
    static constexpr std::uintmax_t kMaxFileBytes = 64ULL * 1024ULL * 1024ULL;

    [[nodiscard]] static IncidentBundle load_directory(const std::filesystem::path& bundle_dir);
};

}  // namespace rca::ingest
