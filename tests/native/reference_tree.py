"""Where a git revision keeps the shared engine's sources."""

import subprocess
from pathlib import Path


def engine_prefix(root: Path, revision: str) -> str:
    """Returns the revision's engine source directory, relative to the root.

    The engine moved from src/ to engine/src/, and the differential tests may
    be given a reference from before that.
    """
    for prefix in ("engine/src", "src"):
        listing = subprocess.run(
            ["git", "ls-tree", "--name-only", revision, "--",
             f"{prefix}/runtime/kj_g3.c"],
            cwd=root, check=False, capture_output=True, text=True)
        if listing.returncode == 0 and listing.stdout.strip():
            return prefix
    return "engine/src"
