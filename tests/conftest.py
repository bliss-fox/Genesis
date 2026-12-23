"""Read-only M2.2 runtime shared by otherwise independent native processes."""
import os
from pathlib import Path
import sys

import pytest

# Shared live-window harness: import as `harness.<module>` (tests/harness, ADR-022).
if str(Path(__file__).resolve().parent) not in sys.path:
    sys.path.insert(0, str(Path(__file__).resolve().parent))


@pytest.fixture(scope="session")
def m22_blank_exe(tmp_path_factory):
    # Each caller imports the same driver and writes into a fresh --out directory.
    from harness.window_driver import sha256_file, stage_blank_client
    from harness.session_runtime import _runtime

    src = Path(os.environ.get("GENESIS_VIEWER_DIR", Path(__file__).resolve().parents[1] / "build/world_viewer"))
    app = stage_blank_client(src, tmp_path_factory.mktemp("m22") / "blank")
    expected = {p.relative_to(src): sha256_file(p) for p in src.rglob("*")
                if p.is_file() and _runtime(p.relative_to(src).as_posix())}

    def verify():
        assert expected == {p.relative_to(app.parent): sha256_file(p)
                            for p in app.parent.rglob("*") if p.is_file()}

    verify()
    yield app
    # Wicked writes its diagnostic log next to the running executable at exit.
    log = app.with_name("log.txt")
    if log.exists():
        assert b"GraphicsDevice_DX12" in log.read_bytes()
        log.rename(app.parent.parent / "wicked-exit.log")
    verify()
