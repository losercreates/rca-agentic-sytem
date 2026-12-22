#include "rca/db/rca_repo.hpp"

#include <pqxx/pqxx>

#include <string>
#include <vector>

namespace rca::db {
namespace {

std::optional<std::string> opt_str_col(const pqxx::field& f) {
    if (f.is_null()) {
        return std::nullopt;
    }
    return f.as<std::string>();
}

}  // namespace

RcaRepo::RcaRepo(PgClient& pg) : pg_(pg) {}

void RcaRepo::update_incident_status(const std::string& incident_id, const std::string& status) {
    pqxx::work tx(pg_.raw_connection());
    tx.exec_params(
        "UPDATE incidents SET status = $2, updated_at = NOW() WHERE incident_id = $1",
        incident_id, status);
    tx.commit();
}

void RcaRepo::clear_tool_calls(const std::string& incident_id) {
    pqxx::work tx(pg_.raw_connection());
    tx.exec_params("DELETE FROM tool_calls WHERE incident_id = $1", incident_id);
    tx.commit();
}

void RcaRepo::insert_tool_call(const core::ToolCallRecord& record) {
    pqxx::work tx(pg_.raw_connection());
    const std::string args_json = record.tool_args.dump();
    const std::string summary_json = record.tool_result_summary.dump();
    const std::string evidence_json = nlohmann::json(record.returned_evidence_ids).dump();
    const std::optional<std::string> provider =
        record.llm_provider.empty() ? std::nullopt : std::optional<std::string>(record.llm_provider);
    const std::optional<std::string> model =
        record.llm_model.empty() ? std::nullopt : std::optional<std::string>(record.llm_model);

    tx.exec_params(
        "INSERT INTO tool_calls ("
        "  incident_id, step_index, step_type, tool_name, tool_args,"
        "  tool_result_summary, returned_evidence_ids, llm_provider, llm_model,"
        "  prompt_tokens, completion_tokens, estimated_cost_usd, latency_ms,"
        "  status, error_message"
        ") VALUES ("
        "  $1, $2, $3, $4, $5::jsonb, $6::jsonb,"
        "  ARRAY(SELECT jsonb_array_elements_text($7::jsonb)),"
        "  $8, $9, $10, $11, $12, $13, $14, $15"
        ")",
        record.incident_id,
        record.step_index,
        record.step_type,
        record.tool_name,
        args_json,
        summary_json,
        evidence_json,
        provider,
        model,
        record.prompt_tokens,
        record.completion_tokens,
        record.estimated_cost_usd,
        record.latency_ms,
        record.status,
        record.error_message);
    tx.commit();
}

void RcaRepo::insert_rca_report(const core::RcaReport& report,
                                 const nlohmann::json& raw_llm_response,
                                 const nlohmann::json& verification_errors,
                                 const std::string& llm_provider,
                                 const std::string& llm_model) {
    pqxx::work tx(pg_.raw_connection());
    const std::string timeline_json = nlohmann::json(report.timeline).dump();
    const std::string claims_json = nlohmann::json(report.claims).dump();
    const std::string mitigation_json = report.recommended_mitigation.dump();
    const std::string raw_json = raw_llm_response.dump();
    const std::string errors_json = verification_errors.dump();
    const std::string hallucinated_json = nlohmann::json(report.hallucinated_ids).dump();

    tx.exec_params(
        "INSERT INTO rca_reports ("
        "  report_id, incident_id, root_cause_service, root_cause_summary,"
        "  confidence_score, timeline, claims, recommended_mitigation,"
        "  raw_llm_response, verified, verification_errors, hallucinated_ids,"
        "  citation_precision, retry_count, total_tool_calls,"
        "  total_prompt_tokens, total_completion_tokens, total_cost_usd, total_latency_ms,"
        "  llm_provider, llm_model"
        ") VALUES ("
        "  $1, $2, $3, $4, $5, $6::jsonb, $7::jsonb, $8::jsonb, $9::jsonb,"
        "  $10, $11::jsonb, ARRAY(SELECT jsonb_array_elements_text($12::jsonb)),"
        "  $13, $14, $15, $16, $17, $18, $19, $20, $21"
        ") ON CONFLICT (report_id) DO UPDATE SET "
        "  root_cause_service = EXCLUDED.root_cause_service,"
        "  root_cause_summary = EXCLUDED.root_cause_summary,"
        "  confidence_score = EXCLUDED.confidence_score,"
        "  timeline = EXCLUDED.timeline,"
        "  claims = EXCLUDED.claims,"
        "  recommended_mitigation = EXCLUDED.recommended_mitigation,"
        "  raw_llm_response = EXCLUDED.raw_llm_response,"
        "  verified = EXCLUDED.verified,"
        "  verification_errors = EXCLUDED.verification_errors,"
        "  hallucinated_ids = EXCLUDED.hallucinated_ids,"
        "  citation_precision = EXCLUDED.citation_precision,"
        "  retry_count = EXCLUDED.retry_count,"
        "  total_tool_calls = EXCLUDED.total_tool_calls,"
        "  total_prompt_tokens = EXCLUDED.total_prompt_tokens,"
        "  total_completion_tokens = EXCLUDED.total_completion_tokens,"
        "  total_cost_usd = EXCLUDED.total_cost_usd,"
        "  total_latency_ms = EXCLUDED.total_latency_ms",
        report.report_id,
        report.incident_id,
        report.root_cause_service,
        report.root_cause_summary,
        report.confidence_score,
        timeline_json,
        claims_json,
        mitigation_json,
        raw_json,
        report.verified,
        errors_json,
        hallucinated_json,
        report.citation_precision,
        report.retry_count,
        report.total_tool_calls,
        report.total_prompt_tokens,
        report.total_completion_tokens,
        report.total_cost_usd,
        report.total_latency_ms,
        llm_provider,
        llm_model);
    tx.commit();
}

std::optional<core::RcaReport> RcaRepo::get_latest_rca_report(const std::string& incident_id) {
    pqxx::read_transaction tx(pg_.raw_connection());
    const auto res = tx.exec_params(
        "SELECT report_id, incident_id, root_cause_service, root_cause_summary,"
        "  confidence_score, timeline::text, claims::text, recommended_mitigation::text,"
        "  verified, COALESCE(array_to_json(hallucinated_ids)::text, '[]'),"
        "  citation_precision, retry_count, total_tool_calls,"
        "  total_prompt_tokens, total_completion_tokens, total_cost_usd::double precision,"
        "  total_latency_ms "
        "FROM rca_reports "
        "WHERE incident_id = $1 "
        "ORDER BY created_at DESC "
        "LIMIT 1",
        incident_id);
    if (res.empty()) {
        return std::nullopt;
    }
    const auto& r = res[0];
    core::RcaReport rep;
    rep.report_id = r[0].as<std::string>();
    rep.incident_id = r[1].as<std::string>();
    rep.root_cause_service = r[2].as<std::string>();
    rep.root_cause_summary = r[3].as<std::string>();
    rep.confidence_score = r[4].as<double>();
    rep.timeline = nlohmann::json::parse(r[5].as<std::string>()).get<std::vector<core::RcaTimelineEntry>>();
    rep.claims = nlohmann::json::parse(r[6].as<std::string>()).get<std::vector<core::RcaClaim>>();
    rep.recommended_mitigation = nlohmann::json::parse(r[7].as<std::string>());
    rep.verified = r[8].as<bool>();
    rep.hallucinated_ids = nlohmann::json::parse(r[9].as<std::string>()).get<std::vector<std::string>>();
    rep.citation_precision = r[10].as<double>();
    rep.retry_count = r[11].as<int>();
    rep.total_tool_calls = r[12].as<int>();
    rep.total_prompt_tokens = r[13].as<int>();
    rep.total_completion_tokens = r[14].as<int>();
    rep.total_cost_usd = r[15].as<double>();
    rep.total_latency_ms = r[16].as<int>();
    return rep;
}

std::vector<core::ToolCallRecord> RcaRepo::get_tool_calls(const std::string& incident_id) {
    pqxx::read_transaction tx(pg_.raw_connection());
    const auto res = tx.exec_params(
        "SELECT incident_id, step_index, step_type, tool_name,"
        "  tool_args::text, tool_result_summary::text,"
        "  COALESCE(array_to_json(returned_evidence_ids)::text, '[]'),"
        "  llm_provider, llm_model, prompt_tokens, completion_tokens,"
        "  estimated_cost_usd::double precision, latency_ms, status, error_message "
        "FROM tool_calls "
        "WHERE incident_id = $1 "
        "ORDER BY step_index ASC, id ASC",
        incident_id);

    std::vector<core::ToolCallRecord> out;
    out.reserve(res.size());
    for (const auto& r : res) {
        core::ToolCallRecord tc;
        tc.incident_id = r[0].as<std::string>();
        tc.step_index = r[1].as<int>();
        tc.step_type = r[2].as<std::string>();
        tc.tool_name = r[3].as<std::string>();
        tc.tool_args = nlohmann::json::parse(r[4].as<std::string>());
        tc.tool_result_summary = nlohmann::json::parse(r[5].as<std::string>());
        tc.returned_evidence_ids =
            nlohmann::json::parse(r[6].as<std::string>()).get<std::vector<std::string>>();
        tc.llm_provider = opt_str_col(r[7]).value_or("");
        tc.llm_model = opt_str_col(r[8]).value_or("");
        tc.prompt_tokens = r[9].as<int>();
        tc.completion_tokens = r[10].as<int>();
        tc.estimated_cost_usd = r[11].as<double>();
        tc.latency_ms = r[12].as<int>();
        tc.status = r[13].as<std::string>();
        tc.error_message = opt_str_col(r[14]);
        out.push_back(std::move(tc));
    }
    return out;
}

}  // namespace rca::db
