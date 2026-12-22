#include "rca/agent/investigator.hpp"

#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

#include <nlohmann/json.hpp>

#include "rca/agent/tool_router.hpp"
#include "rca/verify/citation_verifier.hpp"

namespace rca::agent {
namespace {

using Clock = std::chrono::steady_clock;

int elapsed_ms(Clock::time_point start, Clock::time_point end) {
    return static_cast<int>(
        std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count());
}

std::string make_report_id(const std::string& incident_id) {
    const auto ts_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::system_clock::now().time_since_epoch())
                           .count();
    return "rep_" + incident_id + "_" + std::to_string(ts_ms);
}

std::string build_system_prompt(int max_tool_calls) {
    return "You are a senior Site Reliability Engineer performing Root Cause Analysis (RCA).\n"
           "Investigate the incident using the provided read-only tools.\n"
           "Rules:\n"
           "1. You have a hard budget of at most " + std::to_string(max_tool_calls) +
           " tool calls total. Use them purposefully across logs, metrics, traces, and deploys.\n"
           "2. Every claim and timeline event MUST cite exact evidence_ids returned by tool calls "
           "(log_id, metric_window_id, span_id, deploy_id). NEVER invent or guess an ID.\n"
           "3. When finished investigating, respond with ONLY a valid JSON object matching:\n"
           "{\n"
           "  \"root_cause_service\": \"<service-name>\",\n"
           "  \"root_cause_summary\": \"<concise technical summary>\",\n"
           "  \"confidence_score\": 0.0_to_1.0,\n"
           "  \"timeline\": [{\"ts\": \"<ISO-8601>\", \"service\": \"<svc>\", \"event\": \"<desc>\", \"evidence_ids\": [\"...\"]}],\n"
           "  \"claims\": [{\"claim\": \"<technical claim>\", \"evidence_ids\": [\"<at least 1 tool-returned id>\"]}],\n"
           "  \"recommended_mitigation\": {\"immediate_actions\": [\"...\"], \"long_term_fixes\": [\"...\"]}\n"
           "}\n";
}

std::string build_initial_user_prompt(const core::Incident& inc,
                                      const std::vector<core::LogCluster>& clusters) {
    nlohmann::json cluster_arr = nlohmann::json::array();
    for (const auto& c : clusters) {
        cluster_arr.push_back({
            {"cluster_id", c.cluster_id},
            {"service", c.service},
            {"severity", c.severity},
            {"occurrence_count", c.occurrence_count},
            {"first_seen", c.first_seen},
            {"last_seen", c.last_seen},
            {"anomaly_score", c.anomaly_score},
            {"template", c.template_str},
        });
    }

    nlohmann::json summary{
        {"incident_id", inc.incident_id},
        {"title", inc.title},
        {"severity", inc.severity},
        {"fault_started_at", inc.fault_started_at},
        {"window_start", inc.window_start},
        {"window_end", inc.window_end},
        {"affected_services", inc.affected_services},
        {"raw_log_count", inc.raw_log_count},
        {"dedup_cluster_count", inc.dedup_cluster_count},
        {"top_anomaly_clusters", std::move(cluster_arr)},
    };
    return "Investigate this incident and produce the verified JSON RCA report:\n" +
           summary.dump(2);
}

std::string build_retry_feedback(const core::VerificationResult& ver,
                                 const std::unordered_set<std::string>& allowed_ids) {
    std::vector<std::string> sorted_allowed(allowed_ids.begin(), allowed_ids.end());
    std::sort(sorted_allowed.begin(), sorted_allowed.end());
    if (sorted_allowed.size() > 60) {
        sorted_allowed.resize(60);
    }
    nlohmann::json feedback{
        {"error", "Your RCA JSON failed deterministic verification."},
        {"schema_errors", ver.schema_errors},
        {"hallucinated_ids", ver.hallucinated_ids},
        {"valid_evidence_ids_available", sorted_allowed},
        {"instruction",
         "Output ONLY a corrected JSON object matching the schema. "
         "Every evidence_id MUST appear verbatim in valid_evidence_ids_available."},
    };
    return feedback.dump(2);
}

}  // namespace

Investigator::Investigator(db::TelemetryRepo& telemetry_repo,
                           db::RcaRepo& rca_repo,
                           llm::LlmGateway& gateway)
    : telemetry_repo_(telemetry_repo), rca_repo_(rca_repo), gateway_(gateway) {}

core::RcaReport Investigator::investigate(const std::string& incident_id) {
    const auto t_total_start = Clock::now();

    const auto inc_opt = telemetry_repo_.get_incident(incident_id);
    if (!inc_opt.has_value()) {
        throw std::runtime_error("Incident not found: " + incident_id);
    }
    const auto& inc = *inc_opt;
    const auto clusters = telemetry_repo_.get_top_log_clusters(incident_id, 20);

    rca_repo_.update_incident_status(incident_id, "investigating");
    rca_repo_.clear_tool_calls(incident_id);

    const auto& budget = gateway_.config();
    const int max_tool_calls = std::max(1, budget.max_tool_calls);
    const std::string report_id = make_report_id(incident_id);

    nlohmann::json messages = nlohmann::json::array({
        {{"role", "system"}, {"content", build_system_prompt(max_tool_calls)}},
        {{"role", "user"}, {"content", build_initial_user_prompt(inc, clusters)}},
    });

    ToolRouter router(telemetry_repo_);
    std::unordered_set<std::string> allowed_evidence_ids;

    int step_index = 0;
    int tool_calls_used = 0;
    int total_prompt_tokens = 0;
    int total_completion_tokens = 0;
    double total_cost_usd = 0.0;
    int retry_count = 0;

    std::string final_content;
    nlohmann::json final_raw_llm = nlohmann::json::object();

    auto budget_exhausted = [&]() -> bool {
        return (total_prompt_tokens + total_completion_tokens) >= budget.max_tokens_per_incident ||
               total_cost_usd >= budget.max_cost_usd_per_incident;
    };

    try {
        // Bounded investigation loop (max_tool_calls turns + 1 forced synthesis turn)
        for (int turn = 0; turn <= max_tool_calls + 1; ++turn) {
            if (budget_exhausted()) {
                core::ToolCallRecord brec;
                brec.incident_id = incident_id;
                brec.step_index = ++step_index;
                brec.step_type = "rca_synthesis";
                brec.tool_name = "__budget_guard__";
                brec.llm_provider = budget.provider;
                brec.llm_model = budget.model;
                brec.status = "budget_exceeded";
                brec.error_message = "Token or USD budget exceeded before synthesis";
                rca_repo_.insert_tool_call(brec);
                break;
            }

            const bool force_synthesis = (tool_calls_used >= max_tool_calls);
            if (force_synthesis) {
                messages.push_back({
                    {"role", "user"},
                    {"content",
                     "Tool call cap reached (" + std::to_string(max_tool_calls) +
                         "). Synthesize your final JSON RCA report now using only evidence IDs already returned."},
                });
            }

            const auto resp = gateway_.chat_completion(
                messages,
                force_synthesis ? nlohmann::json::array() : ToolRouter::tool_schemas(),
                /*require_json_object=*/force_synthesis);

            total_prompt_tokens += resp.prompt_tokens;
            total_completion_tokens += resp.completion_tokens;
            total_cost_usd += resp.estimated_cost_usd;

            if (!resp.tool_calls.empty() && !force_synthesis) {
                // Preserve assistant tool_calls turn in conversation history
                nlohmann::json assistant_msg = resp.raw_response["choices"][0]["message"];
                messages.push_back(std::move(assistant_msg));

                bool attributed_tokens = false;
                for (const auto& tc_req : resp.tool_calls) {
                    if (tool_calls_used >= max_tool_calls) {
                        core::ToolCallRecord cap_rec;
                        cap_rec.incident_id = incident_id;
                        cap_rec.step_index = ++step_index;
                        cap_rec.step_type = "tool_call";
                        cap_rec.tool_name = tc_req.name;
                        cap_rec.tool_args = tc_req.arguments;
                        cap_rec.llm_provider = budget.provider;
                        cap_rec.llm_model = budget.model;
                        cap_rec.status = "budget_exceeded";
                        cap_rec.error_message = "Hard cap of max_tool_calls reached";
                        rca_repo_.insert_tool_call(cap_rec);

                        messages.push_back({
                            {"role", "tool"},
                            {"tool_call_id", tc_req.id},
                            {"content", R"({"error":"Hard cap of max_tool_calls reached; synthesize final JSON RCA now."})"},
                        });
                        continue;
                    }

                    ++tool_calls_used;
                    const auto exec_res = router.execute(
                        incident_id, inc.window_end, tc_req.name, tc_req.arguments);

                    for (const auto& eid : exec_res.returned_evidence_ids) {
                        allowed_evidence_ids.insert(eid);
                    }

                    core::ToolCallRecord rec;
                    rec.incident_id = incident_id;
                    rec.step_index = ++step_index;
                    rec.step_type = "tool_call";
                    rec.tool_name = tc_req.name;
                    rec.tool_args = tc_req.arguments;
                    rec.tool_result_summary = exec_res.result_json;
                    rec.returned_evidence_ids = exec_res.returned_evidence_ids;
                    rec.llm_provider = budget.provider;
                    rec.llm_model = budget.model;
                    if (!attributed_tokens) {
                        rec.prompt_tokens = resp.prompt_tokens;
                        rec.completion_tokens = resp.completion_tokens;
                        rec.estimated_cost_usd = resp.estimated_cost_usd;
                        attributed_tokens = true;
                    }
                    rec.latency_ms = resp.latency_ms + exec_res.latency_ms;
                    rec.status = exec_res.ok ? "ok" : "error";
                    if (!exec_res.ok) {
                        rec.error_message = exec_res.error_message;
                    }
                    rca_repo_.insert_tool_call(rec);

                    messages.push_back({
                        {"role", "tool"},
                        {"tool_call_id", tc_req.id},
                        {"content", exec_res.result_json.dump()},
                    });
                }
                continue;
            }

            // Final synthesis response
            final_content = resp.content;
            final_raw_llm = resp.raw_response;
            core::ToolCallRecord syn_rec;
            syn_rec.incident_id = incident_id;
            syn_rec.step_index = ++step_index;
            syn_rec.step_type = "rca_synthesis";
            syn_rec.tool_name = "__llm_synthesis__";
            syn_rec.llm_provider = budget.provider;
            syn_rec.llm_model = budget.model;
            syn_rec.prompt_tokens = resp.prompt_tokens;
            syn_rec.completion_tokens = resp.completion_tokens;
            syn_rec.estimated_cost_usd = resp.estimated_cost_usd;
            syn_rec.latency_ms = resp.latency_ms;
            syn_rec.status = "ok";
            rca_repo_.insert_tool_call(syn_rec);
            break;
        }

        // Verify schema + deterministic citations (allow <= 1 bounded self-correction retry)
        core::RcaReport report;
        report.report_id = report_id;
        report.incident_id = incident_id;
        core::VerificationResult ver;
        auto parsed_opt = verify::CitationVerifier::extract_json_object(final_content);
        if (parsed_opt.has_value()) {
            ver = verify::CitationVerifier::validate_and_verify(
                *parsed_opt, allowed_evidence_ids, incident_id, report_id, report);
        } else {
            ver.valid = false;
            ver.schema_errors.emplace_back("LLM output is not a valid JSON object");
        }

        if (!ver.valid && !budget_exhausted()) {
            retry_count = 1;
            messages.push_back({{"role", "assistant"}, {"content", final_content}});
            messages.push_back({
                {"role", "user"},
                {"content", build_retry_feedback(ver, allowed_evidence_ids)},
            });

            const auto retry_resp = gateway_.chat_completion(
                messages, nlohmann::json::array(), /*require_json_object=*/true);

            total_prompt_tokens += retry_resp.prompt_tokens;
            total_completion_tokens += retry_resp.completion_tokens;
            total_cost_usd += retry_resp.estimated_cost_usd;
            final_content = retry_resp.content;
            final_raw_llm = retry_resp.raw_response;

            core::ToolCallRecord retry_rec;
            retry_rec.incident_id = incident_id;
            retry_rec.step_index = ++step_index;
            retry_rec.step_type = "citation_retry";
            retry_rec.tool_name = "__llm_citation_retry__";
            retry_rec.llm_provider = budget.provider;
            retry_rec.llm_model = budget.model;
            retry_rec.prompt_tokens = retry_resp.prompt_tokens;
            retry_rec.completion_tokens = retry_resp.completion_tokens;
            retry_rec.estimated_cost_usd = retry_resp.estimated_cost_usd;
            retry_rec.latency_ms = retry_resp.latency_ms;
            retry_rec.status = "ok";
            rca_repo_.insert_tool_call(retry_rec);

            parsed_opt = verify::CitationVerifier::extract_json_object(final_content);
            if (parsed_opt.has_value()) {
                ver = verify::CitationVerifier::validate_and_verify(
                    *parsed_opt, allowed_evidence_ids, incident_id, report_id, report);
            } else {
                ver = core::VerificationResult{};
                ver.valid = false;
                ver.schema_errors.emplace_back("Retry LLM output is not a valid JSON object");
                report = core::RcaReport{};
                report.report_id = report_id;
                report.incident_id = incident_id;
            }
        }

        if (report.root_cause_service.empty()) {
            report.root_cause_service = "unknown";
        }
        if (report.root_cause_summary.empty()) {
            report.root_cause_summary = "Investigation failed schema/citation verification.";
        }
        report.retry_count = retry_count;
        report.total_tool_calls = tool_calls_used;
        report.total_prompt_tokens = total_prompt_tokens;
        report.total_completion_tokens = total_completion_tokens;
        report.total_cost_usd = total_cost_usd;
        report.total_latency_ms = elapsed_ms(t_total_start, Clock::now());

        nlohmann::json ver_errors{
            {"schema_errors", ver.schema_errors},
            {"hallucinated_ids", ver.hallucinated_ids},
        };
        rca_repo_.insert_rca_report(
            report, final_raw_llm, ver_errors, budget.provider, budget.model);
        rca_repo_.update_incident_status(incident_id, "completed");

        return report;
    } catch (...) {
        try {
            rca_repo_.update_incident_status(incident_id, "failed");
        } catch (...) {
        }
        throw;
    }
}

}  // namespace rca::agent
