# AGENTS.md — Cognitive SRE Incident Auto-Triage & RCA Engine

All coding sessions and automated agents working in this repository MUST follow these strict architectural, environment, and security constraints.

---

## 1. Environment & Target Hardware
- **Host:** 24 GB RAM laptop, no dedicated GPU.
- **OS / Runtime:** Windows 11 + WSL2 (`Ubuntu 24.04.4 LTS`, `x86_64`).
- **Compiler & Build:** `g++ 13.3+` / `clang++ 18.1+` with **C++20** (`-std=c++20`), `CMake 3.28+`, `Ninja`.
- **LLMs:** Hosted LLMs ONLY via provider-agnostic OpenAI-compatible C++ HTTP client targeting **OpenRouter** or **Gemini API Tier 1**. No local models.

## 2. Primary Stack (Strictly Enforced)
- **Backend & Orchestrator:** Modern **C++20** (`CMake`, `nlohmann/json`, `spdlog`, `libpqxx`, `hiredis`, `libcurl` or `cpp-httplib` + OpenSSL, `GoogleTest`).
  - Telemetry ingestion, Drain-style log deduplication/clustering, bounded tool-calling investigation loop, and deterministic citation verification MUST be implemented in C++.
- **Python Scope:** Python 3.12+ is permitted **ONLY** for offline synthetic data generation, dataset conversion (`RCAEval RE3-OB`), and the evaluation/benchmark runner.
- **Messaging & Rate Limiting:** Redis 7+ (Redis Streams for event ingestion/replay + token-bucket rate limiting).
- **Database:** PostgreSQL 16+ (composite-indexed telemetry tables + `JSONB` for tool-call traces, incident state, and citation-verified RCA reports).
- **Frontend (Phase 5):** Lightweight React + Vite Incident Replay UI.
- **Orchestration:** Single `docker-compose.yml` running PostgreSQL, Redis, C++ backend, and (later) Frontend.

## 3. Explicit Non-Goals (DO NOT ADD)
- **NO** Kafka, Kubernetes, Neo4j, Elasticsearch, AWS SQS/EventBridge/DynamoDB, or heavy multi-container microservice meshes.
- **NO** Python agent frameworks (no LangChain, CrewAI, AutoGen, LlamaIndex).
- **NO** vector databases, RAG pipelines, or generic chatbot interfaces.
- **NO** local LLM inference (Ollama, llama.cpp, vLLM, etc.).

## 4. Core AI Guardrails
1. **Deterministic Compression First:** Compress 500–2,000 raw logs down to ~10–20 anomaly clusters in C++ before spending any LLM tokens.
2. **Bounded Investigation Loop:** Hard cap of **max 6 tool calls per incident**, token-budget guard, USD cost cap, and exponential backoff on `429`/`5xx`.
3. **4 Strict Read-Only Tools:**
   - `search_logs(service, severity, query, start_ts, end_ts, limit)` -> returns `log_id`
   - `query_metrics(service, metric_name, start_ts, end_ts)` -> returns `metric_window_id`
   - `get_trace(trace_id)` / `list_error_traces(service, start_ts, end_ts)` -> returns `span_id`
   - `get_recent_deploys(service, window_minutes)` -> returns `deploy_id`
4. **Deterministic Citation Verifier:** Every claim in `rca_reports.claims[]` must attach `evidence_ids[]`. C++ verifier cross-checks every cited ID against the exact set of IDs returned by tool calls in `tool_calls.returned_evidence_ids` for that incident. At most **1** bounded self-correction retry is permitted.

## 5. Security & Code Quality Rules
- **SQL Injection Prevention:** NEVER concatenate strings to build SQL. Always use `libpqxx` parameterized queries (`exec_params` / `pqxx::params`).
- **Secrets Management:** NEVER hardcode API keys, DB passwords, or tokens in source files. Read from environment variables / `.env` (gitignored) and never log secrets.
- **Network Binding:** Bind local PostgreSQL, Redis, and HTTP test/dev servers strictly to `127.0.0.1` (never `0.0.0.0`).
- **Git & Cleanliness:** Do not commit `build/`, `.env`, or generated `data/synthetic/*/` outputs. Preserve unrelated comments and docstrings.
