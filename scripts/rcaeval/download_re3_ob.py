"""Selective downloader for RCAEval RE3-OB Parquet cases from Hugging Face."""

from __future__ import annotations

import argparse
import json
from pathlib import Path

from scripts.rcaeval.common import ensure_within_base

HF_REPO_ID = "phamquiluan/RCAEval"
ZENODO_URL = "https://zenodo.org/records/14590730"


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Selectively download RCAEval RE3-OB cases from Hugging Face."
    )
    parser.add_argument("--output-dir", type=Path, default=Path("data/rcaeval/raw"))
    parser.add_argument("--limit", type=int, default=0, help="Optional max cases to download (0 = all)")
    args = parser.parse_args()

    out_dir = args.output_dir.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    try:
        from huggingface_hub import HfApi, hf_hub_download  # type: ignore[import-not-found]
    except ImportError:
        print(
            "huggingface_hub is not installed in the active Python interpreter.\n"
            "Option A (recommended, selective Parquet download):\n"
            "  uv run --with huggingface_hub python3 -m scripts.rcaeval.download_re3_ob\n"
            f"Option B (manual Zenodo archive):\n"
            f"  Download RE3-OB.zip from {ZENODO_URL} into {out_dir}\n"
            "  Then run: python3 -m scripts.rcaeval.convert_re3_ob --input-dir <path/to/RE3-OB.zip> --validate"
        )
        return 1

    api = HfApi()
    repo_files = api.list_repo_files(repo_id=HF_REPO_ID, repo_type="dataset")
    re3_files = [
        f for f in repo_files
        if "re3ob" in f.lower() or "re3-ob" in f.lower() or "re3_ob" in f.lower()
    ]
    if not re3_files:
        print(
            f"No RE3-OB files matched in {HF_REPO_ID}. "
            f"Try manual download from {ZENODO_URL}."
        )
        return 1

    # Group by case directory so --limit fetches complete cases
    cases: dict[str, list[str]] = {}
    for f in sorted(re3_files):
        parent = str(Path(f).parent)
        cases.setdefault(parent, []).append(f)

    case_keys = sorted(cases.keys())
    if args.limit > 0:
        case_keys = case_keys[: args.limit]

    downloaded: list[str] = []
    for ck in case_keys:
        for rel in cases[ck]:
            dest_check = ensure_within_base(out_dir, out_dir / rel)
            local_path = hf_hub_download(
                repo_id=HF_REPO_ID,
                filename=rel,
                repo_type="dataset",
                local_dir=str(out_dir),
            )
            ensure_within_base(out_dir, Path(local_path))
            downloaded.append(str(dest_check.relative_to(out_dir)))

    print(
        json.dumps(
            {
                "repo": HF_REPO_ID,
                "cases_downloaded": len(case_keys),
                "files_downloaded": len(downloaded),
                "output_dir": str(out_dir),
            },
            indent=2,
        )
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
