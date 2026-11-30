"""Makes the shared contract importable without installing it."""
from __future__ import annotations

import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[4]
CONTRACT_PY = REPO / "shared" / "contract" / "python"
if str(CONTRACT_PY) not in sys.path:
    sys.path.insert(0, str(CONTRACT_PY))
