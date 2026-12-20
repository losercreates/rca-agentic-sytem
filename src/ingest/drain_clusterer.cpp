#include "rca/ingest/drain_clusterer.hpp"

#include <openssl/evp.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace rca::ingest {
namespace {

bool is_hex_str(std::string_view sv) {
    if (sv.empty()) {
        return false;
    }
    for (char c : sv) {
        if (!std::isxdigit(static_cast<unsigned char>(c))) {
            return false;
        }
    }
    return true;
}

bool contains_digit(std::string_view sv) {
    return std::any_of(sv.begin(), sv.end(), [](char c) {
        return std::isdigit(static_cast<unsigned char>(c)) != 0;
    });
}

bool is_ipv4_like(std::string_view sv) {
    int dots = 0;
    for (char c : sv) {
        if (c == '.') {
            ++dots;
        } else if (!std::isdigit(static_cast<unsigned char>(c)) && c != ':') {
            return false;
        }
    }
    return dots == 3;
}

bool is_dynamic_kv_value(std::string_view val) {
    if (val.empty()) {
        return false;
    }
    if (val.rfind("http://", 0) == 0 || val.rfind("https://", 0) == 0) {
        return true;
    }
    if (is_ipv4_like(val) || contains_digit(val)) {
        return true;
    }
    if (val.size() >= 6 && is_hex_str(val)) {
        return true;
    }
    return false;
}

bool is_dynamic_standalone(std::string_view val) {
    if (val.empty()) {
        return false;
    }
    if (val.rfind("http://", 0) == 0 || val.rfind("https://", 0) == 0) {
        return true;
    }
    if (is_ipv4_like(val)) {
        return true;
    }
    if (std::isdigit(static_cast<unsigned char>(val.front()))) {
        return true;
    }
    if (val.size() >= 8 && is_hex_str(val)) {
        return true;
    }
    return false;
}

struct NormalizedMessage {
    std::vector<std::string> tokens;
    std::vector<std::string> captured_vars;
};

NormalizedMessage tokenize_and_mask(std::string_view message) {
    NormalizedMessage res;
    std::size_t i = 0;
    while (i < message.size()) {
        while (i < message.size() && std::isspace(static_cast<unsigned char>(message[i]))) {
            ++i;
        }
        if (i >= message.size()) {
            break;
        }
        std::size_t j = i;
        while (j < message.size() && !std::isspace(static_cast<unsigned char>(message[j]))) {
            ++j;
        }
        const std::string_view tok = message.substr(i, j - i);
        i = j;

        // Check key=value pattern (preserve key=, mask dynamic value)
        const auto eq = tok.find('=');
        if (eq != std::string_view::npos && eq > 0 && eq + 1 < tok.size()) {
            const auto key = tok.substr(0, eq);
            auto val = tok.substr(eq + 1);
            // Strip trailing punctuation like ',' or ')' for detection
            std::string_view core_val = val;
            std::string suffix;
            while (!core_val.empty() &&
                   (core_val.back() == ',' || core_val.back() == ')' || core_val.back() == ';')) {
                suffix.insert(suffix.begin(), core_val.back());
                core_val.remove_suffix(1);
            }
            if (is_dynamic_kv_value(core_val)) {
                res.tokens.push_back(std::string(key) + "=<*>" + suffix);
                res.captured_vars.emplace_back(core_val);
                continue;
            }
        }

        if (is_dynamic_standalone(tok)) {
            res.tokens.emplace_back("<*>");
            res.captured_vars.emplace_back(tok);
        } else {
            res.tokens.emplace_back(tok);
        }
    }
    return res;
}

double severity_weight(std::string_view sev) {
    if (sev == "FATAL") return 10.0;
    if (sev == "ERROR") return 6.0;
    if (sev == "WARN") return 2.5;
    if (sev == "INFO") return 0.2;
    if (sev == "DEBUG") return 0.05;
    return 0.02;
}

bool has_error_keyword(std::string_view tpl) {
    std::string lower;
    lower.reserve(tpl.size());
    for (char c : tpl) {
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    static constexpr std::array<std::string_view, 15> kKeywords = {
        "timeout", "timed out", "deadline_exceeded", "oom", "econnreset",
        "exhausted", "failed", "unavailable", "not available", "502",
        "503", "504", "jwks", "retransmit", "packet_loss"};
    for (const auto kw : kKeywords) {
        if (lower.find(kw) != std::string::npos) {
            return true;
        }
    }
    return false;
}

double parse_iso_utc_seconds(const std::string& iso) {
    if (iso.size() < 19) {
        return 0.0;
    }
    std::tm tm{};
    std::istringstream iss(iso.substr(0, 19));
    iss >> std::get_time(&tm, "%Y-%m-%dT%H:%M:%S");
    if (iss.fail()) {
        return 0.0;
    }
    return static_cast<double>(timegm(&tm));
}

struct DrainNode {
    std::unordered_map<std::string, DrainNode> children;
    std::vector<std::size_t> cluster_indices;
};

struct InternalCluster {
    std::string service;
    std::string severity;
    std::vector<std::string> template_tokens;
    int occurrence_count = 0;
    std::string first_seen;
    std::string last_seen;
    std::string sample_log_id;
    std::string sample_message;
    std::vector<std::vector<std::string>> tokens_sample;
    std::vector<std::size_t> log_indices;
};

std::string join_tokens(const std::vector<std::string>& tokens) {
    std::string out;
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        if (i > 0) out.push_back(' ');
        out += tokens[i];
    }
    return out;
}

double token_similarity(const std::vector<std::string>& tpl,
                        const std::vector<std::string>& msg,
                        int& non_wildcard_matches) {
    non_wildcard_matches = 0;
    if (tpl.size() != msg.size() || tpl.empty()) {
        return 0.0;
    }
    int matches = 0;
    for (std::size_t i = 0; i < tpl.size(); ++i) {
        if (tpl[i] == msg[i]) {
            ++matches;
            if (tpl[i] != "<*>") {
                ++non_wildcard_matches;
            }
        } else if (tpl[i] == "<*>") {
            ++matches;
        }
    }
    return static_cast<double>(matches) / static_cast<double>(tpl.size());
}

}  // namespace

DrainClusterer::DrainClusterer(DrainConfig config) : config_(config) {}

std::string DrainClusterer::sha256_hex(const std::string& input) {
    EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    if (!ctx) {
        return "";
    }
    unsigned char hash[EVP_MAX_MD_SIZE];
    unsigned int hash_len = 0;
    if (EVP_DigestInit_ex(ctx, EVP_sha256(), nullptr) != 1 ||
        EVP_DigestUpdate(ctx, input.data(), input.size()) != 1 ||
        EVP_DigestFinal_ex(ctx, hash, &hash_len) != 1) {
        EVP_MD_CTX_free(ctx);
        return "";
    }
    EVP_MD_CTX_free(ctx);

    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(hash_len * 2);
    for (unsigned int i = 0; i < hash_len; ++i) {
        out.push_back(kHex[(hash[i] >> 4U) & 0x0FU]);
        out.push_back(kHex[hash[i] & 0x0FU]);
    }
    return out;
}

std::vector<core::LogCluster> DrainClusterer::cluster(
    const std::string& incident_id,
    std::vector<core::LogRecord>& logs) const {
    if (logs.empty()) {
        return {};
    }

    const std::string inc_prefix = sha256_hex(incident_id).substr(0, 8);
    DrainNode root;
    std::vector<InternalCluster> internal_clusters;

    for (std::size_t idx = 0; idx < logs.size(); ++idx) {
        const auto& rec = logs[idx];
        auto norm = tokenize_and_mask(rec.message);
        if (norm.tokens.empty()) {
            norm.tokens.emplace_back("<empty>");
        }

        // Level 1: (service, severity)
        const std::string svc_sev_key = rec.service + "|" + rec.severity;
        auto& l1 = root.children[svc_sev_key];

        // Level 2: token count
        const std::string len_key = std::to_string(norm.tokens.size());
        auto& l2 = l1.children[len_key];

        // Level 3 & 4: first 2 leading tokens (with wildcard edge fallback)
        DrainNode* curr = &l2;
        const std::size_t prefix_depth = std::min<std::size_t>(2, norm.tokens.size());
        for (std::size_t d = 0; d < prefix_depth; ++d) {
            const std::string& tok = norm.tokens[d];
            const std::string edge =
                (tok == "<*>" || (curr->children.find(tok) == curr->children.end() &&
                                  curr->children.size() >= config_.max_children))
                    ? "<*>"
                    : tok;
            curr = &curr->children[edge];
        }

        // Leaf similarity search
        std::size_t best_idx = internal_clusters.size();
        double best_sim = -1.0;
        for (const std::size_t cand_idx : curr->cluster_indices) {
            int non_wc = 0;
            const double sim =
                token_similarity(internal_clusters[cand_idx].template_tokens, norm.tokens, non_wc);
            if (sim >= config_.sim_threshold && non_wc >= 1 && sim > best_sim) {
                best_sim = sim;
                best_idx = cand_idx;
            }
        }

        if (best_idx == internal_clusters.size()) {
            InternalCluster nc;
            nc.service = rec.service;
            nc.severity = rec.severity;
            nc.template_tokens = norm.tokens;
            nc.occurrence_count = 1;
            nc.first_seen = rec.ts;
            nc.last_seen = rec.ts;
            nc.sample_log_id = rec.log_id;
            nc.sample_message = rec.message;
            if (!norm.captured_vars.empty()) {
                nc.tokens_sample.push_back(std::move(norm.captured_vars));
            }
            nc.log_indices.push_back(idx);
            internal_clusters.push_back(std::move(nc));
            curr->cluster_indices.push_back(best_idx);
        } else {
            auto& ic = internal_clusters[best_idx];
            for (std::size_t t = 0; t < ic.template_tokens.size(); ++t) {
                if (ic.template_tokens[t] != norm.tokens[t]) {
                    ic.template_tokens[t] = "<*>";
                }
            }
            ++ic.occurrence_count;
            if (rec.ts < ic.first_seen) ic.first_seen = rec.ts;
            if (rec.ts > ic.last_seen) ic.last_seen = rec.ts;
            if (!norm.captured_vars.empty() &&
                ic.tokens_sample.size() < config_.max_tokens_sample) {
                ic.tokens_sample.push_back(std::move(norm.captured_vars));
            }
            ic.log_indices.push_back(idx);
        }
    }

    // Merge any clusters that converged to identical templates after generalization
    std::unordered_map<std::string, std::size_t> merged_map;
    std::vector<core::LogCluster> out;
    out.reserve(internal_clusters.size());

    for (const auto& ic : internal_clusters) {
        const std::string tpl_str = join_tokens(ic.template_tokens);
        const std::string hash_input = ic.service + "|" + ic.severity + "|" + tpl_str;
        const std::string tpl_hash = sha256_hex(hash_input).substr(0, 16);
        const std::string dedup_key = hash_input;

        auto it = merged_map.find(dedup_key);
        if (it == merged_map.end()) {
            const std::string cid = "cls_" + inc_prefix + "_" + tpl_hash;
            core::LogCluster c;
            c.cluster_id = cid;
            c.incident_id = incident_id;
            c.service = ic.service;
            c.severity = ic.severity;
            c.template_str = tpl_str;
            c.template_hash = tpl_hash;
            c.occurrence_count = ic.occurrence_count;
            c.first_seen = ic.first_seen;
            c.last_seen = ic.last_seen;
            c.sample_log_id = ic.sample_log_id;
            c.sample_message = ic.sample_message;
            c.tokens_sample = ic.tokens_sample;

            const std::size_t out_idx = out.size();
            merged_map.emplace(dedup_key, out_idx);
            out.push_back(std::move(c));

            for (const std::size_t log_idx : ic.log_indices) {
                logs[log_idx].template_id = tpl_hash;
                logs[log_idx].cluster_id = cid;
            }
        } else {
            auto& existing = out[it->second];
            existing.occurrence_count += ic.occurrence_count;
            if (ic.first_seen < existing.first_seen) existing.first_seen = ic.first_seen;
            if (ic.last_seen > existing.last_seen) existing.last_seen = ic.last_seen;
            for (const std::size_t log_idx : ic.log_indices) {
                logs[log_idx].template_id = existing.template_hash;
                logs[log_idx].cluster_id = existing.cluster_id;
            }
        }
    }

    // Compute anomaly_score and sort descending
    for (auto& c : out) {
        const double sev_w = severity_weight(c.severity);
        const double t0 = parse_iso_utc_seconds(c.first_seen);
        const double t1 = parse_iso_utc_seconds(c.last_seen);
        const double span_min = std::max(1.0, (t1 - t0) / 60.0);
        const double rate_per_min = static_cast<double>(c.occurrence_count) / span_min;
        const double burst_mult = 1.0 + std::min(2.0, std::log1p(rate_per_min) * 0.35);
        const double kw_boost = has_error_keyword(c.template_str) ? 1.5 : 0.0;
        c.anomaly_score =
            sev_w * (1.0 + std::log1p(static_cast<double>(c.occurrence_count))) * burst_mult +
            kw_boost;
    }

    std::sort(out.begin(), out.end(), [](const core::LogCluster& a, const core::LogCluster& b) {
        if (a.anomaly_score != b.anomaly_score) {
            return a.anomaly_score > b.anomaly_score;
        }
        return a.occurrence_count > b.occurrence_count;
    });

    return out;
}

}  // namespace rca::ingest
