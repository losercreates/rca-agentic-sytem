import type { EvidenceRecord, TraceSpan } from '../types';

interface Props {
  evidence: EvidenceRecord | null;
  loading: boolean;
  error: string | null;
  traceSpans: TraceSpan[] | null;
  onClose: () => void;
  onLoadTrace: (traceId: string) => void;
}

function MetricSparkline({
  points,
}: {
  points: Array<{ ts: string; value: number; is_anomaly: boolean }>;
}) {
  if (points.length === 0) return null;
  const vals = points.map((p) => p.value);
  const min = Math.min(...vals);
  const max = Math.max(...vals);
  const span = Math.max(1e-6, max - min);
  const coords = points.map((p, i) => {
    const x = points.length === 1 ? 180 : Math.round((i / (points.length - 1)) * 340 + 10);
    const y = Math.round(90 - ((p.value - min) / span) * 70);
    return { x, y, anom: p.is_anomaly };
  });
  const polyline = coords.map((c) => `${c.x},${c.y}`).join(' ');

  return (
    <svg className="sparkline-svg" viewBox="0 0 360 110" role="img" aria-label="Metric window sparkline">
      <rect x="0" y="0" width="360" height="110" rx="6" fill="#0f172a" />
      <polyline fill="none" stroke="#8b5cf6" strokeWidth="2" points={polyline} />
      {coords.map((c, i) => (
        <circle key={i} cx={c.x} cy={c.y} r="3.2" fill={c.anom ? '#ef4444' : '#a78bfa'} />
      ))}
    </svg>
  );
}

export function EvidenceDrawer({
  evidence,
  loading,
  error,
  traceSpans,
  onClose,
  onLoadTrace,
}: Props) {
  if (!evidence && !loading && !error) return null;

  const data = evidence?.data ?? {};
  const traceId = typeof data.trace_id === 'string' && data.trace_id ? data.trace_id : '';
  const points = Array.isArray(data.points)
    ? (data.points as Array<{ ts: string; value: number; is_anomaly: boolean }>)
    : [];

  return (
    <div className="drawer-backdrop" onClick={onClose}>
      <div className="drawer" onClick={(e) => e.stopPropagation()}>
        <div className="drawer-header">
          <div>
            <div className="label">Evidence Drill-Down</div>
            <div className="mono drawer-id">{evidence?.evidence_id ?? 'Loading...'}</div>
          </div>
          <button type="button" className="btn" onClick={onClose}>
            Close
          </button>
        </div>

        {loading && <div className="empty-state">Fetching record from PostgreSQL...</div>}
        {error && <div className="error-note">{error}</div>}

        {evidence && evidence.type === 'metric_window' && (
          <div className="drawer-section">
            <span className="badge badge-info">Metric Window</span>
            <MetricSparkline points={points} />
            <pre className="json-block">
              {JSON.stringify(
                {
                  service: data.service,
                  metric_name: data.metric_name,
                  unit: data.unit,
                  window_start: data.window_start,
                  window_end: data.window_end,
                  min: data.min,
                  avg: data.avg,
                  p95: data.p95,
                  max: data.max,
                  any_anomaly: data.any_anomaly,
                },
                null,
                2
              )}
            </pre>
          </div>
        )}

        {evidence && evidence.type !== 'metric_window' && (
          <div className="drawer-section">
            <span className="badge badge-info">{evidence.type.toUpperCase()}</span>
            <pre className="json-block">{JSON.stringify(data, null, 2)}</pre>
          </div>
        )}

        {traceId && (
          <div className="drawer-section">
            <button type="button" className="btn btn-primary" onClick={() => onLoadTrace(traceId)}>
              Load Full Trace ({traceId})
            </button>
          </div>
        )}

        {traceSpans && traceSpans.length > 0 && (
          <div className="drawer-section">
            <h3>Trace Spans ({traceSpans.length})</h3>
            <div className="table-wrap">
              <table className="data-table">
                <thead>
                  <tr>
                    <th>Service</th>
                    <th>Operation</th>
                    <th>Duration</th>
                    <th>Status</th>
                  </tr>
                </thead>
                <tbody>
                  {traceSpans.map((s) => (
                    <tr key={s.span_id} className={s.is_error ? 'row-err' : ''}>
                      <td className="mono">{s.service}</td>
                      <td className="mono">{s.operation_name}</td>
                      <td className="mono">{s.duration_ms.toFixed(1)}ms</td>
                      <td className="mono">{s.status_code}</td>
                    </tr>
                  ))}
                </tbody>
              </table>
            </div>
          </div>
        )}
      </div>
    </div>
  );
}
