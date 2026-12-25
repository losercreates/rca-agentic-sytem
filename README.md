# Cognitive SRE Incident Auto-Triage & RCA Engine

A local-first, production-styled **AI-powered SRE Incident Triage & Root Cause Analysis (RCA) Engine** built in **C++20**, **PostgreSQL 16**, **Redis 7**, and **React + Vite**.

- **Deterministic Compression First:** Compresses 500–2,000 noisy raw log lines into ~10–35 Drain anomaly clusters in C++ before spending a single LLM token (**67.8x–86.5x** measured compression).
- **Bounded Investigation State Machine:** Hard-caps each incident at **max 6 tool calls** (enforced even across parallel tool-call turns), cumulative token & USD cost guards, Redis Lua token-bucket rate limiting, and exponential backoff on `429`/`5xx`.
- **Deterministic Citation Verifier:** Every claim and timeline event must attach exact `evidence_ids[]` (`log_`, `mw_`, `span_`, `dep_`) cross-checked in C++ against exact tool-returned IDs (`<= 1` bounded self-correction retry).
- **Incident Replay UI:** Lightweight React + Vite + TypeScript console (`127.0.0.1:5173`) with step-by-step replay controls, Drain compression view, tool-call trace timeline, and click-to-drill-down evidence verification backed by a zero-dependency C++20 read-only API (`127.0.0.1:8080`).

---

## Architecture

```mermaid
flowchart LR
    subgraph Sources["Telemetry Sources"]
        SYN["5 Synthetic Outage Scenarios<br/>(Python stdlib)"]
        RE3["30 Real RCAEval RE3-OB Cases<br/>(Google Online Boutique)"]
    end

    SYN & RE3 --> INGEST["C++20 StreamIngestor<br/>(Pipelined XADD -> XREADGROUP)"]
    INGEST --> RD[("Redis 7<br/>Streams + Lua Token Bucket")]
    RD --> DRAIN["C++20 DrainClusterer<br/>(4-Level Prefix Tree + SHA-256)"]
    DRAIN --> PG[("PostgreSQL 16<br/>8 Tables, Composite & pg_trgm GIN")]

    PG --> LOOP["C++20 Investigator State Machine<br/>(Max 6 Tool Calls + Token/USD Guard)"]
    LOOP <-->|"OpenAI-compatible HTTPS<br/>(libcurl + TLS)"| LLM["OpenRouter / Gemini Tier 1"]
    LOOP --> VER["Deterministic CitationVerifier<br/>(Allow-List Check + <=1 Retry)"]
    VER --> PG

    PG --> API["C++20 Read-Only Replay API<br/>(127.0.0.1:8080, GET/OPTIONS)"]
    API --> UI["React + Vite Replay UI<br/>(127.0.0.1:5173)"]
```

### Bounded Investigation & Verification Sequence

```mermaid
sequenceDiagram
    participant I as Investigator (C++20)
    participant T as ToolRouter (Read-Only)
    participant DB as PostgreSQL 16
    participant L as LLM Gateway (OpenRouter)
    participant V as CitationVerifier (C++20)

    I->>DB: Load incident + top 20 Drain clusters (no raw sample_log_id)
    loop While tool_calls < 6 and within token/USD budget
        I->>L: Chat completions + 4 read-only tool schemas
        L-->>I: Tool call requests (logs/metrics/traces/deploys)
        I->>T: Execute up to remaining tool budget
        T->>DB: Parameterized exec_params query
        DB-->>T: Rows + explicit evidence_ids
        T-->>I: Compact JSON + append to allow-list
        I->>DB: Persist tool_calls audit row
    end
    I->>L: Force structured JSON RCA synthesis
    L-->>I: RCA JSON
    I->>V: Validate schema & cross-check every evidence_id
    alt Unverified and retry_count == 0
        I->>L: 1 bounded self-correction retry with valid allow-list
        L-->>I: Corrected RCA JSON
        I->>V: Re-verify schema & citations
    end
    I->>DB: Persist rca_reports (verified, precision, tokens, USD cost)
```

---

## Verified Benchmark Results (`google/gemini-3.8-flash`)

Full per-incident breakdown: [docs/benchmark_report.md](docs/benchmark_report.md).

| Suite | N | Top-1 Accuracy | Verified Rate | Mean Citation Precision | Zero Hallucination | Avg Compression | p50 / p95 Latency | Avg Tool Calls | Avg Cost | Total Cost |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| **`synthetic`** | 5 | **5/5 (100.0%)** | **5/5 (100.0%)** | **1.000** | **100.0%** | **86.5x** (`1227 -> 14.2`) | 45.02s / 50.85s | 6.00 (max 6) | \$0.01080 | \$0.05400 |
| **`re3_ob`** (Real OB) | 30 | **27/30 (90.0%)** | **27/30 (90.0%)** | **0.900** | **100.0%** | **67.8x** (`1800 -> 32.4`) | 42.45s / 55.70s | 6.00 (max 6) | \$0.01136 | \$0.34066 |

- **Total spend across all 35 live investigations:** **`\$0.39466`** (~39.5 cents USD), **0 hallucinations**.
- **`RE3-OB` by fault code:** `f1` 8/9 (88.9%), `f2` 3/3 (100%), `f3` 6/6 (100%), `f4` 6/6 (100%), `f5` 4/6 (66.7%).
- **Why the 3 misses occurred:** 2 `adservice_f5` cases hit the `64,000` token guard before synthesis; 1 `currencyservice_f1_2` failed JSON schema validation after its single retry (none hallucinated an ID).

---

## Key Engineering & Security Highlights

- **C++20 Core + C++17 `libpqxx` ABI Isolation:** Ubuntu 24.04's packaged `libpqxx 7.8.1` is built with C++17 (no `std::source_location`). Isolating DB repositories inside the `rca_db` C++17 static target keeps all callers, agent logic, and tests pure C++20 and links cleanly in both `Debug` and `Release`.
- **SQL & Redis Injection Defense:** All PostgreSQL queries use static SQL literals with `libpqxx` `exec_params`; all Redis commands use binary-safe `redisCommandArgv` / `redisAppendCommandArgv` and atomic Lua `EVAL`.
- **Label-Free Evaluation Sampling:** `scripts/rcaeval/convert_re3_ob.py` samples logs/metrics/traces strictly by time window, severity, and latency across all services without reading ground-truth labels.
- **Loopback-Only Read-Only Replay API:** Binds strictly to `127.0.0.1`, allows only `GET`/`OPTIONS`, validates all path IDs, sets `nosniff`/`DENY`/`no-store`/CSP headers, and uses zero-inline-style React JSX.
- **SHA-256 Git Repository CI:** Uses native `git init --object-format=sha256` checkout in [ci.yml](.github/workflows/ci.yml).

---

## Quickstart (Ubuntu 24.04 / WSL2)

### 1. Install Dependencies
```bash
sudo apt-get update && sudo apt-get install -y \
  build-essential cmake ninja-build pkg-config \
  libpq-dev libpqxx-dev libhiredis-dev nlohmann-json3-dev \
  libspdlog-dev libssl-dev libcurl4-openssl-dev libgtest-dev postgresql-client redis-tools
```

### 2. Start PostgreSQL 16 & Redis 7 and Apply Migrations
```bash
cp -n .env.example .env
# Edit .env with your OpenRouter or Gemini API Tier 1 key for live --investigate runs
docker compose up -d postgres redis
./scripts/migrate.sh
```

### 3. Build C++20 Project & Run Tests
```bash
cmake --preset debug
cmake --build --preset debug --parallel
python3 -m scripts.synthetic.generate_scenarios --seed 42 --validate
ctest --preset debug --output-on-failure
python3 -m unittest discover -s scripts/tests -v
```

### 4. Ingest & Run Investigations
```bash
./build/debug/rca_engine --ingest-all data/synthetic
./build/debug/rca_engine --investigate inc_syn_04_bad_config_deploy
./build/debug/rca_engine --report inc_syn_04_bad_config_deploy
```

### 5. Launch the Incident Replay UI (One Command)
```bash
npm --prefix frontend install
./scripts/demo_replay.sh
# Open http://127.0.0.1:5173
```

---

## Repository Layout

- `include/rca/`, `src/`: C++20 core (`config`, `db` C++17 ABI boundary, `redis`, `ingest`, `llm`, `agent`, `verify`, `api`).
- `migrations/001_init.sql`: 8-table PostgreSQL 16 schema unifying synthetic telemetry and `RCAEval RE3-OB`.
- `scripts/synthetic/`: Deterministic 5-scenario outage generator (pure Python 3.12 stdlib).
- `scripts/rcaeval/`: Selective Hugging Face `RE3-OB` downloader + Parquet/CSV/JSON converter.
- `scripts/eval/`: Automated benchmark runner (`docs/benchmark_report.md`).
- `frontend/`: React + Vite + TypeScript Incident Replay UI (`127.0.0.1:5173`).
- `tests/`, `scripts/tests/`: GoogleTest (C++20) and `unittest` (Python) suites.

See [PROJECT_SPEC.md](PROJECT_SPEC.md) and [AGENTS.md](AGENTS.md) for full specs and constraints.
