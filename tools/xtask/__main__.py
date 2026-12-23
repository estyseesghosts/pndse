"""Runs xtask from a checkout: ``python tools/xtask <command>``.

A port runs the same package from its engine folder, so the package's parent
is put on the path here instead of relying on the current directory.
"""

import pathlib
import sys

_PACKAGE = pathlib.Path(__file__).resolve().parent
# Running a directory puts it first on the path, where its module names could
# shadow the standard library's.
sys.path = [p for p in sys.path if pathlib.Path(p or ".").resolve() != _PACKAGE]
sys.path.insert(0, str(_PACKAGE.parent))

from xtask import cli  # pylint: disable=wrong-import-position

if __name__ == "__main__":
    sys.exit(cli.main(sys.argv[1:]))
