"""Writes a synthetic session file: a simulated flight as the gateway would log it.

    python scripts/make_synthetic_session.py [--out FILE] [--sample]

The session holds ``height``, ``status`` and ``model_height`` messages. It replaces the
live rig for the ghost-ball test and for the twin. ``--sample`` writes the short session
that is shipped with the twin page.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from _bootstrap import M4_ROOT, TWIN_DIR, ensure_environment  # noqa: E402

ensure_environment()

from ultrasonik_m4.config import load_config  # noqa: E402
from ultrasonik_m4.model_file import load_model_file  # noqa: E402
from ultrasonik_m4.session import write_session  # noqa: E402
from ultrasonik_m4.synthetic import SAMPLE_GHOST_MODEL, make_session  # noqa: E402


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--config", type=Path, default=None)
    parser.add_argument("--out", type=Path, default=None)
    parser.add_argument("--model-file", type=Path, default=None)
    parser.add_argument("--sample", action="store_true", help="short session for the twin page")
    arguments = parser.parse_args()
    config = load_config(arguments.config)
    model_path = arguments.model_file or config.model_parameter_file
    if arguments.sample:
        model = SAMPLE_GHOST_MODEL
        default_out = TWIN_DIR / "public" / "sample_session.jsonl"
    else:
        try:
            model = load_model_file(model_path)
        except FileNotFoundError:
            print(f"model parameter file not found: {model_path}", file=sys.stderr)
            print("Run  python scripts/fit_model.py  first.", file=sys.stderr)
            return 1
        default_out = M4_ROOT / "data" / "synthetic_session.jsonl"
    lines = make_session(config, model, sample=arguments.sample)
    path = write_session(arguments.out or default_out, lines)
    print(f"wrote {len(lines)} messages to {path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
