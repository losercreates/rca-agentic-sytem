#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
cd "${REPO_ROOT}"

API_PORT="${REPLAY_API_PORT:-8080}"
BINARY="${REPO_ROOT}/build/debug/rca_engine"

if [[ ! -x "${BINARY}" ]]; then
  echo "ERROR: ${BINARY} not found. Run: cmake --preset debug && cmake --build --preset debug" >&2
  exit 1
fi

if [[ ! -d "${REPO_ROOT}/frontend/node_modules" ]]; then
  echo "ERROR: frontend/node_modules not found. Run: npm --prefix frontend install" >&2
  exit 1
fi

echo "Ensuring PostgreSQL 16 and Redis 7 are running..."
docker compose up -d postgres redis >/dev/null
"${BINARY}" --health-check

API_PID=""
UI_PID=""
cleanup() {
  echo ""
  echo "Shutting down Replay API and UI..."
  if [[ -n "${UI_PID}" ]]; then kill "${UI_PID}" 2>/dev/null || true; fi
  if [[ -n "${API_PID}" ]]; then kill "${API_PID}" 2>/dev/null || true; fi
}
trap cleanup INT TERM EXIT

"${BINARY}" --serve --port "${API_PORT}" &
API_PID=$!

echo "Starting Incident Replay UI at http://127.0.0.1:5173 ..."
npm --prefix "${REPO_ROOT}/frontend" run dev &
UI_PID=$!

wait "${API_PID}" "${UI_PID}"
