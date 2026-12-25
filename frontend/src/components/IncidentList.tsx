import type { Incident } from '../types';

interface Props {
  incidents: Incident[];
  selectedId: string | null;
  sourceFilter: string;
  searchQuery: string;
  onSourceChange: (src: string) => void;
  onSearchChange: (q: string) => void;
  onSelect: (id: string) => void;
}

export function IncidentList({
  incidents,
  selectedId,
  sourceFilter,
  searchQuery,
  onSourceChange,
  onSearchChange,
  onSelect,
}: Props) {
  const filtered = incidents.filter((inc) => {
    if (sourceFilter !== 'all' && inc.source !== sourceFilter) return false;
    if (!searchQuery.trim()) return true;
    const q = searchQuery.toLowerCase();
    return (
      inc.incident_id.toLowerCase().includes(q) ||
      inc.title.toLowerCase().includes(q) ||
      (inc.summary.ground_truth_service ?? '').toLowerCase().includes(q) ||
      (inc.summary.fault_type ?? '').toLowerCase().includes(q)
    );
  });

  const synCount = incidents.filter((i) => i.source === 'synthetic').length;
  const re3Count = incidents.filter((i) => i.source === 'rcaeval_re3_ob').length;

  return (
    <aside className="sidebar">
      <div className="sidebar-header">
        <div className="sidebar-title">Incidents ({incidents.length})</div>
        <input
          type="search"
          className="search-input"
          placeholder="Filter id, service, fault..."
          value={searchQuery}
          onChange={(e) => onSearchChange(e.target.value)}
        />
        <div className="filter-tabs">
          <button
            type="button"
            className={sourceFilter === 'all' ? 'tab active' : 'tab'}
            onClick={() => onSourceChange('all')}
          >
            All ({incidents.length})
          </button>
          <button
            type="button"
            className={sourceFilter === 'synthetic' ? 'tab active' : 'tab'}
            onClick={() => onSourceChange('synthetic')}
          >
            Synthetic ({synCount})
          </button>
          <button
            type="button"
            className={sourceFilter === 'rcaeval_re3_ob' ? 'tab active' : 'tab'}
            onClick={() => onSourceChange('rcaeval_re3_ob')}
          >
            RE3-OB ({re3Count})
          </button>
        </div>
      </div>

      <div className="incident-list">
        {filtered.map((inc) => {
          const isSelected = inc.incident_id === selectedId;
          const s = inc.summary;
          return (
            <button
              type="button"
              key={inc.incident_id}
              className={isSelected ? 'incident-item selected' : 'incident-item'}
              onClick={() => onSelect(inc.incident_id)}
            >
              <div className="incident-row-top">
                <span className="incident-name">{inc.scenario_name}</span>
                {s.has_report && (
                  <span className={s.top1_hit ? 'badge badge-pass' : 'badge badge-fail'}>
                    {s.top1_hit ? 'PASS' : 'MISS'}
                  </span>
                )}
              </div>
              <div className="incident-row-meta">
                <span className="mono">{inc.source === 'synthetic' ? 'SYN' : 'RE3'}</span>
                <span>{inc.compression_ratio > 0 ? `${inc.compression_ratio.toFixed(0)}x` : '—'}</span>
                <span>
                  {s.has_report && s.total_cost_usd !== undefined
                    ? `$${s.total_cost_usd.toFixed(4)}`
                    : inc.status}
                </span>
                {s.has_report && (
                  <span className={s.verified ? 'dot dot-ok' : 'dot dot-err'} title={s.verified ? 'Verified' : 'Unverified'} />
                )}
              </div>
            </button>
          );
        })}
        {filtered.length === 0 && <div className="empty-state">No matching incidents.</div>}
      </div>
    </aside>
  );
}
