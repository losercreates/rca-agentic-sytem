#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

if [[ -f "${REPO_ROOT}/.env" ]]; then
  set -a
  # shellcheck disable=SC1091
  source "${REPO_ROOT}/.env"
  set +a
fi

PGUSER="${PGUSER:-rca_app}"
PGDATABASE="${PGDATABASE:-rca_engine}"
PGHOST="${PGHOST:-127.0.0.1}"
PGPORT="${PGPORT:-5432}"

run_psql_file() {
  local sql_file="$1"
  if command -v docker >/dev/null 2>&1 && docker compose -f "${REPO_ROOT}/docker-compose.yml" ps --status running postgres 2>/dev/null | grep -q postgres; then
    docker compose -f "${REPO_ROOT}/docker-compose.yml" exec -T postgres \
      psql -v ON_ERROR_STOP=1 -U "${PGUSER}" -d "${PGDATABASE}" < "${sql_file}"
  elif command -v psql >/dev/null 2>&1; then
    psql -v ON_ERROR_STOP=1 -h "${PGHOST}" -p "${PGPORT}" -U "${PGUSER}" -d "${PGDATABASE}" -f "${sql_file}"
  else
    echo "ERROR: Neither running 'postgres' Docker service nor local 'psql' found." >&2
    exit 1
  fi
}

for migration in "${REPO_ROOT}"/migrations/*.sql; do
  echo "Applying migration: $(basename "${migration}")"
  run_psql_file "${migration}"
done

echo "All migrations applied successfully."
