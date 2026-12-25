import { useEffect, useMemo, useState } from 'react';
import {
  fetchBenchmark,
  fetchEvidence,
  fetchIncidentDetail,
  fetchIncidents,
  fetchTrace,
} from './api';
import { BenchmarkView } from './components/BenchmarkView';
import { CompressionPanel } from './components/CompressionPanel';
import { EvidenceDrawer } from './components/EvidenceDrawer';
import { IncidentList } from './components/IncidentList';
import { RcaReportPanel } from './components/RcaReportPanel';
import { ReplayControls } from './components/ReplayControls';
import { ToolCallTrace } from './components/ToolCallTrace';
import type {
  BenchmarkPayload,
  EvidenceRecord,
  Incident,
  IncidentDetail,
  TraceSpan,
} from './types';

export default function App() {
  const [view, setView] = useState<'replay' | 'benchmark'>('replay');
  const [incidents, setIncidents] = useState<Incident[]>([]);
  const [selectedId, setSelectedId] = useState<string | null>(null);
  const [sourceFilter, setSourceFilter] = useState<string>('all');
  const [searchQuery, setSearchQuery] = useState<string>('');
  const [detail, setDetail] = useState<IncidentDetail | null>(null);
  const [benchmark, setBenchmark] = useState<BenchmarkPayload | null>(null);
  const [loadingList, setLoadingList] = useState<boolean>(true);
  const [error, setError] = useState<string | null>(null);

  // Replay state
  const [replayStep, setReplayStep] = useState<number>(0);
  const [playing, setPlaying] = useState<boolean>(false);
  const [expandClusters, setExpandClusters] = useState<boolean>(false);

  // Evidence drill-down drawer
  const [evidence, setEvidence] = useState<EvidenceRecord | null>(null);
  const [evidenceLoading, setEvidenceLoading] = useState<boolean>(false);
  const [evidenceError, setEvidenceError] = useState<string | null>(null);
  const [traceSpans, setTraceSpans] = useState<TraceSpan[] | null>(null);

  useEffect(() => {
    let cancelled = false;
    setLoadingList(true);
    Promise.all([fetchIncidents(), fetchBenchmark().catch(() => null)])
      .then(([incs, bm]) => {
        if (cancelled) return;
        setIncidents(incs);
        setBenchmark(bm);
        if (incs.length > 0) {
          const preferred =
            incs.find((i) => i.incident_id === 'inc_syn_04_bad_config_deploy') ?? incs[0];
          setSelectedId(preferred.incident_id);
        }
      })
      .catch((err: unknown) => {
        if (!cancelled) {
          setError(err instanceof Error ? err.message : 'Failed to load incidents');
        }
      })
      .finally(() => {
        if (!cancelled) setLoadingList(false);
      });
    return () => {
      cancelled = true;
    };
  }, []);

  useEffect(() => {
    if (!selectedId) return;
    let cancelled = false;
    setPlaying(false);
    setExpandClusters(false);
    setEvidence(null);
    setTraceSpans(null);
    fetchIncidentDetail(selectedId)
      .then((d) => {
        if (cancelled) return;
        setDetail(d);
        setReplayStep(2 + d.tool_calls.length);
      })
      .catch((err: unknown) => {
        if (!cancelled) {
          setError(err instanceof Error ? err.message : 'Failed to load incident detail');
        }
      });
    return () => {
      cancelled = true;
    };
  }, [selectedId]);

  const maxStep = useMemo(() => {
    if (!detail) return 0;
    return 2 + detail.tool_calls.length;
  }, [detail]);

  useEffect(() => {
    if (!playing) return;
    if (replayStep >= maxStep) {
      setPlaying(false);
      return;
    }
    const timer = window.setTimeout(() => {
      setReplayStep((prev) => Math.min(maxStep, prev + 1));
    }, 900);
    return () => window.clearTimeout(timer);
  }, [playing, replayStep, maxStep]);

  const stageLabel = useMemo(() => {
    if (!detail) return '';
    if (replayStep === 0) return 'Stage 1: Fault Triggered';
    if (replayStep === 1) return 'Stage 2: Drain Log Compression';
    if (replayStep < maxStep) {
      const tc = detail.tool_calls[replayStep - 2];
      return `Stage 3: ${tc ? tc.tool_name : 'Tool Call'}`;
    }
    return 'Stage 4: Verified RCA Report';
  }, [detail, replayStep, maxStep]);

  function handleSelectEvidence(evidenceId: string) {
    if (!detail) return;
    setEvidence(null);
    setTraceSpans(null);
    setEvidenceError(null);
    setEvidenceLoading(true);
    fetchEvidence(detail.incident.incident_id, evidenceId)
      .then((rec) => setEvidence(rec))
      .catch((err: unknown) => {
        setEvidenceError(err instanceof Error ? err.message : 'Failed to load evidence');
      })
      .finally(() => setEvidenceLoading(false));
  }

  function handleLoadTrace(traceId: string) {
    if (!detail) return;
    fetchTrace(detail.incident.incident_id, traceId)
      .then((res) => setTraceSpans(res.spans))
      .catch((err: unknown) => {
        setEvidenceError(err instanceof Error ? err.message : 'Failed to load trace');
      });
  }

  return (
    <div className="app-shell">
      <header className="topbar">
        <div className="brand">
          <span className="brand-dot" />
          <span>Cognitive SRE RCA Engine</span>
          <span className="brand-sub">Incident Replay UI</span>
        </div>
        <nav className="topbar-nav">
          <button
            type="button"
            className={view === 'replay' ? 'nav-btn active' : 'nav-btn'}
            onClick={() => setView('replay')}
          >
            Incident Replay
          </button>
          <button
            type="button"
            className={view === 'benchmark' ? 'nav-btn active' : 'nav-btn'}
            onClick={() => setView('benchmark')}
          >
            Benchmark Report
          </button>
        </nav>
      </header>

      {error && <div className="error-banner">{error}</div>}

      <div className="workspace">
        <IncidentList
          incidents={incidents}
          selectedId={selectedId}
          sourceFilter={sourceFilter}
          searchQuery={searchQuery}
          onSourceChange={setSourceFilter}
          onSearchChange={setSearchQuery}
          onSelect={(id) => {
            setSelectedId(id);
            setView('replay');
          }}
        />

        <main className="main-content">
          {view === 'benchmark' ? (
            <BenchmarkView benchmark={benchmark} />
          ) : loadingList || !detail ? (
            <div className="card empty-state">
              {loadingList ? 'Loading incidents from 127.0.0.1:8080...' : 'Select an incident.'}
            </div>
          ) : (
            <div className="replay-stack">
              <section className="card hero-card">
                <div className="card-header">
                  <div>
                    <div className="label mono">{detail.incident.incident_id}</div>
                    <h1>{detail.incident.title}</h1>
                  </div>
                  <div className="header-badges">
                    <span className="badge badge-neutral">{detail.incident.source}</span>
                    <span className="badge badge-warn">{detail.incident.severity}</span>
                  </div>
                </div>
                <div className="meta-strip mono">
                  <span>Fault Start: {detail.incident.fault_started_at}</span>
                  <span>
                    Logs: {detail.incident.raw_log_count} → {detail.incident.dedup_cluster_count} clusters
                  </span>
                  {detail.report && (
                    <>
                      <span>Tool Calls: {detail.report.total_tool_calls}/6</span>
                      <span>Latency: {(detail.report.total_latency_ms / 1000).toFixed(2)}s</span>
                      <span>Cost: ${detail.report.total_cost_usd.toFixed(5)}</span>
                    </>
                  )}
                </div>
                <ReplayControls
                  step={replayStep}
                  maxStep={maxStep}
                  playing={playing}
                  stageLabel={stageLabel}
                  onTogglePlay={() => {
                    if (!playing && replayStep >= maxStep) {
                      setReplayStep(0);
                    }
                    setPlaying((p) => !p);
                  }}
                  onPrev={() => {
                    setPlaying(false);
                    setReplayStep((s) => Math.max(0, s - 1));
                  }}
                  onNext={() => {
                    setPlaying(false);
                    setReplayStep((s) => Math.min(maxStep, s + 1));
                  }}
                  onReset={() => {
                    setPlaying(false);
                    setReplayStep(0);
                  }}
                  onSeek={(s) => {
                    setPlaying(false);
                    setReplayStep(s);
                  }}
                />
              </section>

              {replayStep >= 1 && (
                <CompressionPanel
                  incident={detail.incident}
                  clusters={detail.clusters}
                  expanded={expandClusters}
                  onToggleExpand={() => setExpandClusters((e) => !e)}
                />
              )}

              {replayStep >= 2 && (
                <ToolCallTrace
                  toolCalls={detail.tool_calls}
                  visibleCount={replayStep - 1}
                  onSelectEvidence={handleSelectEvidence}
                />
              )}

              {replayStep >= maxStep && (
                <RcaReportPanel
                  report={detail.report}
                  groundTruthService={detail.incident.ground_truth?.root_cause_service}
                  onSelectEvidence={handleSelectEvidence}
                />
              )}
            </div>
          )}
        </main>
      </div>

      <EvidenceDrawer
        evidence={evidence}
        loading={evidenceLoading}
        error={evidenceError}
        traceSpans={traceSpans}
        onClose={() => {
          setEvidence(null);
          setEvidenceError(null);
          setTraceSpans(null);
        }}
        onLoadTrace={handleLoadTrace}
      />
    </div>
  );
}
