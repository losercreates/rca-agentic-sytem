import type { ToolCall } from '../types';

interface Props {
  toolCalls: ToolCall[];
  visibleCount: number;
  onSelectEvidence: (id: string) => void;
}

function evidenceClass(id: string): string {
  if (id.startsWith('log_')) return 'chip chip-log';
  if (id.startsWith('mw_')) return 'chip chip-mw';
  if (id.startsWith('span_')) return 'chip chip-span';
  if (id.startsWith('dep_')) return 'chip chip-dep';
  return 'chip';
}

export function ToolCallTrace({ toolCalls, visibleCount, onSelectEvidence }: Props) {
  const shown = toolCalls.slice(0, visibleCount);
  const toolOnly = toolCalls.filter((t) => t.step_type === 'tool_call').length;

  return (
    <section className="card">
      <div className="card-header">
        <h2>Bounded Investigation Trace</h2>
        <span className="badge badge-neutral">
          {Math.min(visibleCount, toolCalls.length)} / {toolCalls.length} steps ({toolOnly} tool calls)
        </span>
      </div>

      {shown.length === 0 ? (
        <div className="empty-state">Advance the replay slider to step through LLM tool calls.</div>
      ) : (
        <ol className="trace-list">
          {shown.map((tc) => (
            <li key={`${tc.step_index}-${tc.tool_name}`} className={`trace-step step-${tc.step_type}`}>
              <div className="trace-step-header">
                <span className="mono step-num">#{tc.step_index}</span>
                <span className="trace-type">{tc.step_type.replace('_', ' ')}</span>
                <span className="mono trace-tool">{tc.tool_name}</span>
                <span className={tc.status === 'ok' ? 'badge badge-pass' : 'badge badge-warn'}>
                  {tc.status}
                </span>
                <span className="trace-stats mono">
                  {tc.latency_ms}ms · {tc.prompt_tokens + tc.completion_tokens} tok · $
                  {tc.estimated_cost_usd.toFixed(5)}
                </span>
              </div>

              {tc.step_type === 'tool_call' && (
                <pre className="json-block">{JSON.stringify(tc.tool_args, null, 2)}</pre>
              )}

              {tc.error_message && <div className="error-note">{tc.error_message}</div>}

              {tc.returned_evidence_ids.length > 0 && (
                <div className="chip-row">
                  <span className="chip-label">Returned ({tc.returned_evidence_ids.length}):</span>
                  {tc.returned_evidence_ids.slice(0, 14).map((eid) => (
                    <button
                      type="button"
                      key={eid}
                      className={evidenceClass(eid)}
                      onClick={() => onSelectEvidence(eid)}
                    >
                      {eid}
                    </button>
                  ))}
                  {tc.returned_evidence_ids.length > 14 && (
                    <span className="mono muted">+{tc.returned_evidence_ids.length - 14} more</span>
                  )}
                </div>
              )}
            </li>
          ))}
        </ol>
      )}
    </section>
  );
}
