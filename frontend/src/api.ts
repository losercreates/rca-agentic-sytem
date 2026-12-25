import type {
  BenchmarkPayload,
  EvidenceRecord,
  Incident,
  IncidentDetail,
  TraceSpan,
} from './types';

async function getJson<T>(url: string): Promise<T> {
  const resp = await fetch(url, { method: 'GET', headers: { Accept: 'application/json' } });
  if (!resp.ok) {
    throw new Error(`Request failed (${resp.status}) for ${url}`);
  }
  return (await resp.json()) as T;
}

export function fetchIncidents(source?: string): Promise<Incident[]> {
  const query = source ? `?source=${encodeURIComponent(source)}` : '';
  return getJson<Incident[]>(`/api/incidents${query}`);
}

export function fetchIncidentDetail(incidentId: string): Promise<IncidentDetail> {
  return getJson<IncidentDetail>(`/api/incidents/${encodeURIComponent(incidentId)}`);
}

export function fetchEvidence(incidentId: string, evidenceId: string): Promise<EvidenceRecord> {
  return getJson<EvidenceRecord>(
    `/api/incidents/${encodeURIComponent(incidentId)}/evidence/${encodeURIComponent(evidenceId)}`
  );
}

export function fetchTrace(
  incidentId: string,
  traceId: string
): Promise<{ trace_id: string; spans: TraceSpan[] }> {
  return getJson<{ trace_id: string; spans: TraceSpan[] }>(
    `/api/incidents/${encodeURIComponent(incidentId)}/traces/${encodeURIComponent(traceId)}`
  );
}

export function fetchBenchmark(): Promise<BenchmarkPayload> {
  return getJson<BenchmarkPayload>('/api/benchmark');
}
