"""PlatformIO pre-build check: stop with a clear message if mesh_config.h was not generated."""
from pathlib import Path

Import("env")  # noqa: F821  (provided by PlatformIO)

config = Path(env.subst("$PROJECT_DIR")) / "include" / "mesh_config.h"  # noqa: F821
if not config.exists():
    raise SystemExit(
        "include/mesh_config.h is missing. Generate it from the Mac's light list first:\n"
        "    ../linklite-mac/.venv/bin/python tools/gen_config.py"
    )
