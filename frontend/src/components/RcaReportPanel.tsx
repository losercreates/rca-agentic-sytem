import type { RcaReport } from '../types';

interface Props {
  report: RcaReport | null;
  groundTruthService?: string;
  onSelectEvidence: (id: string) => void;
}

function evidenceClass(id: string, hallucinated: Set<string>): string {
  if (hallucinated.has(id)) return 'chip chip-bad';
  if (id.startsWith('log_')) return 'chip chip-log';
  if (id.startsWith('mw_')) return 'chip chip-mw';
  if (id.startsWith('span_')) return 'chip chip-span';
  if (id.startsWith('dep_')) return 'chip chip-dep';
  return 'chip';
}

export function RcaReportPanel({ report, groundTruthService, onSelectEvidence }: Props) {
  if (!report) {
    return (
      <section className="card">
        <div className="card-header">
          <h2>Citation-Verified RCA Report</h2>
        </div>
        <div className="empty-state">No RCA report persisted for this incident yet.</div>
      </section>
    );
  }

  const hallucinated = new Set(report.hallucinated_ids || []);
  const confPct = Math.round(report.confidence_score * 100);
  const top1Match =
    groundTruthService &&
    report.root_cause_service.toLowerCase().replace(/_/g, '-') ===
      groundTruthService.toLowerCase().replace(/_/g, '-');

  const mitigation = Array.isArray(report.recommended_mitigation)
    ? { immediate_actions: report.recommended_mitigation, long_term_fixes: [] }
    : report.recommended_mitigation;

  return (
    <section className="card">
      <div className="card-header">
        <h2>Citation-Verified RCA Report</h2>
        <div className="header-badges">
          <span className={report.verified ? 'badge badge-pass' : 'badge badge-fail'}>
            {report.verified ? 'VERIFIED' : 'UNVERIFIED'}
          </span>
          <span className="badge badge-info">
            Precision {(report.citation_precision * 100).toFixed(1)}%
          </span>
          {report.retry_count > 0 && (
            <span className="badge badge-warn">Self-Corrected ({report.retry_count} retry)</span>
          )}
        </div>
      </div>

      <div className="rca-hero">
        <div>
          <div className="label">Predicted Root-Cause Service</div>
          <div className="rca-service mono">
            {report.root_cause_service}
            {groundTruthService && (
              <span className={top1Match ? 'badge badge-pass ml-8' : 'badge badge-fail ml-8'}>
                GT: {groundTruthService}
              </span>
            )}
          </div>
          <p className="rca-summary">{report.root_cause_summary}</p>
        </div>
        <div className="confidence-box">
          <div className="label">Confidence</div>
          <div className="confidence-val mono">{confPct}%</div>
          <svg viewBox="0 0 120 10" className="conf-svg" aria-label={`Confidence ${confPct}%`}>
            <rect x="0" y="0" width="120" height="10" rx="5" fill="#1e293b" />
            <rect
              x="0"
              y="0"
              width={Math.round((confPct / 100) * 120)}
              height="10"
              rx="5"
              fill={report.verified ? '#22c55e' : '#ef4444'}
            />
          </svg>
        </div>
      </div>

      {report.hallucinated_ids.length > 0 && (
        <div className="error-note">
          Hallucinated IDs flagged by verifier: {report.hallucinated_ids.join(', ')}
        </div>
      )}

      <h3>Verified Claims ({report.claims.length})</h3>
      <div className="claims-list">
        {report.claims.map((c, idx) => (
          <div key={idx} className="claim-card">
            <div className="claim-text">{c.claim}</div>
            <div className="chip-row">
              {c.evidence_ids.map((eid) => (
                <button
                  type="button"
                  key={eid}
                  className={evidenceClass(eid, hallucinated)}
                  onClick={() => onSelectEvidence(eid)}
                >
                  {eid}
                </button>
              ))}
            </div>
          </div>
        ))}
      </div>

      <h3>Incident Timeline ({report.timeline.length})</h3>
      <ol className="timeline-list">
        {report.timeline.map((t, idx) => (
          <li key={idx} className="timeline-item">
            <div className="timeline-head">
              <span className="mono muted">{t.ts}</span>
              <span className="mono">{t.service}</span>
            </div>
            <div>{t.event}</div>
            <div className="chip-row">
              {t.evidence_ids.map((eid) => (
                <button
                  type="button"
                  key={eid}
                  className={evidenceClass(eid, hallucinated)}
                  onClick={() => onSelectEvidence(eid)}
                >
                  {eid}
                </button>
              ))}
            </div>
          </li>
        ))}
      </ol>

      <h3>Recommended Mitigation</h3>
      <div className="mitigation-grid">
        <div>
          <div className="label">Immediate Actions</div>
          <ul>
            {(mitigation.immediate_actions ?? []).map((a, i) => (
              <li key={i}>{a}</li>
            ))}
          </ul>
        </div>
        <div>
          <div className="label">Long-Term Fixes</div>
          <ul>
            {(mitigation.long_term_fixes ?? []).map((a, i) => (
              <li key={i}>{a}</li>
            ))}
          </ul>
        </div>
      </div>
    </section>
  );
}
