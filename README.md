# Cognitive SRE Incident Auto-Triage & RCA Engine

A local-first, production-styled **AI-powered SRE Incident Triage & Root Cause Analysis (RCA) Engine** built in **C++20**, **PostgreSQL 16**, and **Redis 7**.

- **Deterministic Compression:** Compresses 500–2,000 noisy raw log lines into ~10–20 anomaly clusters in C++ before spending any LLM tokens.
- **Bounded Investigation:** Hard-capped 6-step C++ tool-calling state machine with token & USD budget guards.
- **Citation-Verified RCA:** Deterministic C++ verifier cross-checks every cited `evidence_id` against exact tool-returned IDs.

See [PROJECT_SPEC.md](PROJECT_SPEC.md) for the full 5-phase architecture and [AGENTS.md](AGENTS.md) for strict engineering constraints.

---

## Phase 1 Quickstart (Ubuntu 24.04 / WSL2)

### 1. Install C++20 System Dependencies
```bash
sudo apt-get update && sudo apt-get install -y \
  build-essential cmake ninja-build pkg-config \
  libpq-dev libpqxx-dev libhiredis-dev nlohmann-json3-dev \
  libspdlog-dev libssl-dev libcurl4-openssl-dev libgtest-dev postgresql-client redis-tools
```

### 2. Start PostgreSQL 16 & Redis 7 and Apply Migrations
```bash
cp -n .env.example .env
docker compose up -d postgres redis
docker compose ps
./scripts/migrate.sh
```

### 3. Build C++20 Project & Run Smoke Tests
```bash
cmake --preset debug
cmake --build --preset debug
ctest --preset debug --output-on-failure
./build/debug/rca_engine --health-check
```

### 4. Generate & Validate the 5 Synthetic Outage Scenarios
```bash
python3 -m scripts.synthetic.generate_scenarios --seed 42 --validate
```
