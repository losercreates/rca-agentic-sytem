"""CLI entrypoint to generate and validate all 5 synthetic SRE outage scenarios."""

from __future__ import annotations

import argparse
import json
from pathlib import Path

from scripts.synthetic.scenarios import SCENARIO_BUILDERS


def validate_scenario(scenario_dir: Path) -> None:
    required_files = (
        "incident.json",
        "logs.jsonl",
        "metrics.csv",
        "traces.jsonl",
        "deploys.jsonl",
        "ground_truth.json",
    )
    for fname in required_files:
        fpath = scenario_dir / fname
        if not fpath.is_file() or fpath.stat().st_size == 0:
            raise AssertionError(f"Missing or empty file: {fpath}")

    log_lines = (scenario_dir / "logs.jsonl").read_text(encoding="utf-8").splitlines()
    if not (500 <= len(log_lines) <= 2000):
        raise AssertionError(
            f"{scenario_dir.name}: expected 500..2000 logs, got {len(log_lines)}"
        )

    gt = json.loads((scenario_dir / "ground_truth.json").read_text(encoding="utf-8"))
    if not gt.get("root_cause_service"):
        raise AssertionError(f"{scenario_dir.name}: missing root_cause_service in ground_truth.json")


def main() -> int:
    parser = argparse.ArgumentParser(description="Generate 5 synthetic SRE outage scenarios.")
    parser.add_argument(
        "--output-dir",
        type=Path,
        default=Path("data/synthetic"),
        help="Target directory for scenario bundles (default: data/synthetic)",
    )
    parser.add_argument("--seed", type=int, default=42, help="Deterministic RNG seed")
    parser.add_argument(
        "--validate",
        action="store_true",
        help="Validate generated scenario bundles against Phase 1 constraints",
    )
    args = parser.parse_args()

    import random

    output_dir = args.output_dir.resolve()
    output_dir.mkdir(parents=True, exist_ok=True)

    summaries = []
    for idx, builder in enumerate(SCENARIO_BUILDERS):
        rng = random.Random(args.seed + idx)
        summary = builder(output_dir, rng)
        if args.validate:
            validate_scenario(output_dir / summary["scenario_id"])
        summaries.append(summary)

    print(json.dumps({"seed": args.seed, "scenarios": summaries}, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
