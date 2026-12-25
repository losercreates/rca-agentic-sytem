import type { BenchmarkPayload } from '../types';

interface Props {
  benchmark: BenchmarkPayload | null;
}

export function BenchmarkView({ benchmark }: Props) {
  if (!benchmark) {
    return (
      <section className="card">
        <h2>Phase 4 Benchmark Results</h2>
        <div className="empty-state">No benchmark_results.json available yet.</div>
      </section>
    );
  }

  const suiteEntries = Object.entries(benchmark.suites);

  return (
    <div className="benchmark-page">
      <div className="kpi-grid">
        {suiteEntries.map(([name, s]) => (
          <div key={name} className="card kpi-card">
            <div className="label">{name.toUpperCase()} SUITE (N={s.count})</div>
            <div className="kpi-big mono">{(s.top1_accuracy * 100).toFixed(1)}%</div>
            <div className="kpi-sub">
              Top-1 Accuracy ({s.top1_hits}/{s.count}) · Verified {(s.verified_rate * 100).toFixed(1)}%
            </div>
            <div className="kpi-metrics mono">
              <span>Precision: {s.mean_citation_precision.toFixed(3)}</span>
              <span>Zero Hallucinations: {(s.zero_hallucination_rate * 100).toFixed(1)}%</span>
              <span>Compression: {s.avg_compression_ratio.toFixed(1)}x</span>
              <span>p50/p95: {(s.latency_p50_ms / 1000).toFixed(1)}s / {(s.latency_p95_ms / 1000).toFixed(1)}s</span>
              <span>Total Cost: ${s.total_cost_usd.toFixed(4)}</span>
            </div>
          </div>
        ))}
      </div>

      {suiteEntries.map(([name, s]) => {
        const faults = Object.entries(s.by_fault_type);
        return (
          <section key={name} className="card">
            <div className="card-header">
              <h2>Accuracy by Fault Type — {name}</h2>
            </div>
            <div className="fault-bars">
              {faults.map(([ft, fs]) => {
                const pct = Math.round(fs.top1_accuracy * 100);
                return (
                  <div key={ft} className="fault-bar-row">
                    <span className="mono fault-name">{ft}</span>
                    <svg viewBox="0 0 300 14" className="fault-svg" role="img" aria-label={`${ft} ${pct}%`}>
                      <rect x="0" y="0" width="300" height="14" rx="4" fill="#1e293b" />
                      <rect
                        x="0"
                        y="0"
                        width={Math.round((pct / 100) * 300)}
                        height="14"
                        rx="4"
                        fill={pct === 100 ? '#22c55e' : pct >= 80 ? '#3b82f6' : '#f59e0b'}
                      />
                    </svg>
                    <span className="mono fault-stat">
                      {fs.top1_hits}/{fs.count} ({pct}%) · ${fs.avg_cost_usd.toFixed(4)}
                    </span>
                  </div>
                );
              })}
            </div>
          </section>
        );
      })}
    </div>
  );
}
