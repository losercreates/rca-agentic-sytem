import type { Incident, LogCluster } from '../types';

interface Props {
  incident: Incident;
  clusters: LogCluster[];
  expanded: boolean;
  onToggleExpand: () => void;
}

export function CompressionPanel({ incident, clusters, expanded, onToggleExpand }: Props) {
  const raw = Math.max(1, incident.raw_log_count);
  const dedup = incident.dedup_cluster_count;
  const dedupWidth = Math.max(4, Math.round((dedup / raw) * 460));
  const shown = expanded ? clusters : clusters.slice(0, 6);

  return (
    <section className="card">
      <div className="card-header">
        <h2>Deterministic Drain Log Compression</h2>
        <span className="badge badge-info">
          {incident.compression_ratio.toFixed(1)}x compression
        </span>
      </div>

      <svg className="compression-svg" viewBox="0 0 560 72" role="img" aria-label="Raw logs vs deduplicated clusters">
        <text x="0" y="18" fill="#94a3b8" fontSize="11">Raw Logs ({incident.raw_log_count})</text>
        <rect x="0" y="24" width="460" height="12" rx="4" fill="#334155" />
        <rect x="0" y="24" width="460" height="12" rx="4" fill="#64748b" />

        <text x="0" y="54" fill="#94a3b8" fontSize="11">Drain Clusters ({dedup})</text>
        <rect x="0" y="58" width="460" height="12" rx="4" fill="#1e293b" />
        <rect x="0" y="58" width={dedupWidth} height="12" rx="4" fill="#22c55e" />
        <text x="472" y="68" fill="#4ade80" fontSize="11" fontWeight="700">
          -{Math.max(0, (1 - dedup / raw) * 100).toFixed(1)}%
        </text>
      </svg>

      <div className="table-wrap">
        <table className="data-table">
          <thead>
            <tr>
              <th>Service</th>
              <th>Sev</th>
              <th>Count</th>
              <th>Score</th>
              <th>Drain Template</th>
            </tr>
          </thead>
          <tbody>
            {shown.map((c) => (
              <tr key={c.cluster_id}>
                <td className="mono">{c.service}</td>
                <td>
                  <span className={`sev sev-${c.severity.toLowerCase()}`}>{c.severity}</span>
                </td>
                <td className="mono">{c.occurrence_count}</td>
                <td className="mono">{c.anomaly_score.toFixed(1)}</td>
                <td className="mono template-cell">{c.template}</td>
              </tr>
            ))}
          </tbody>
        </table>
      </div>

      {clusters.length > 6 && (
        <button type="button" className="btn btn-link" onClick={onToggleExpand}>
          {expanded ? 'Show top 6 clusters' : `Show all ${clusters.length} clusters`}
        </button>
      )}
    </section>
  );
}
