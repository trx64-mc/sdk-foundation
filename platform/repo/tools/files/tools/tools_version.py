# SPDX-License-Identifier: GPL-3.0-or-later
"""Report the project tools version without a CLI, SDK, checkout or network."""
from pathlib import Path
import re
try:
    import tomllib
except ImportError:
    # macOS can put an older system python3 before an installed Python 3.11+.
    import os
    import shutil
    import sys
    for minor in range(11, 16):
        python = shutil.which(f"python3.{minor}")
        if python and os.path.realpath(python) != os.path.realpath(sys.executable):
            os.execv(python, [python, "-I", __file__])
    raise SystemExit("Set PYTHON to Python 3.11 or newer to read tools.toml")


def main():
    path = Path(__file__).with_name("tools.toml")
    try:
        with path.open("rb") as f:
            version = tomllib.load(f)["tools"]["version"]
        if not isinstance(version, str) or not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", version):
            raise ValueError("expected X.Y.Z")
    except (OSError, KeyError, TypeError, ValueError) as e:
        raise SystemExit(f"{path}: invalid [tools] version: {e}")
    print(f"TRX64 MultiCore Tools {version}")


if __name__ == "__main__":
    main()
