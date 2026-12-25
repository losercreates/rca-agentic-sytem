interface Props {
  step: number;
  maxStep: number;
  playing: boolean;
  stageLabel: string;
  onTogglePlay: () => void;
  onPrev: () => void;
  onNext: () => void;
  onReset: () => void;
  onSeek: (step: number) => void;
}

export function ReplayControls({
  step,
  maxStep,
  playing,
  stageLabel,
  onTogglePlay,
  onPrev,
  onNext,
  onReset,
  onSeek,
}: Props) {
  return (
    <div className="replay-bar">
      <div className="replay-buttons">
        <button type="button" className="btn" onClick={onReset} title="Reset to fault trigger">
          Reset
        </button>
        <button type="button" className="btn" onClick={onPrev} disabled={step <= 0}>
          Prev
        </button>
        <button type="button" className="btn btn-primary" onClick={onTogglePlay}>
          {playing ? 'Pause' : 'Play Replay'}
        </button>
        <button type="button" className="btn" onClick={onNext} disabled={step >= maxStep}>
          Next
        </button>
      </div>
      <div className="replay-scrubber">
        <input
          type="range"
          min={0}
          max={Math.max(1, maxStep)}
          value={step}
          onChange={(e) => onSeek(Number(e.target.value))}
          aria-label="Replay step"
        />
        <div className="replay-meta">
          <span className="mono">
            Step {step} / {maxStep}
          </span>
          <span className="stage-label">{stageLabel}</span>
        </div>
      </div>
    </div>
  );
}
