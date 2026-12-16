"""Worker IPC failure tests. No window is launched, captured or simulated."""
from pathlib import Path
import json
import subprocess
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))


@pytest.mark.parametrize("failure", ["crash", "lost", "truncated", "timeout"])
def test_capture_transport_failure_propagates(tmp_path, failure):
    """Only the transport is exercised. No native library, pixels or participant."""
    import capture_m22

    command = {
        "crash": "import os; os._exit(7)",
        "lost": "pass",
        "truncated": "print('{\"event\":\"frame\",\"bytes\":12}', flush=True)",
        "timeout": "import time; time.sleep(15)",
    }[failure]
    # Failure at startup, EOF, a truncated payload and a hung worker are all fatal.
    worker = capture_m22._Worker([sys.executable, "-B", "-c", command], tmp_path / "probe")
    with pytest.raises((RuntimeError, TimeoutError)):
        with worker:
            worker.receive("frame", timeout=.5)
    assert worker.proc.poll() is not None
    status = json.loads((tmp_path / "probe.exit.json").read_bytes())
    assert status["timed_out"] == (failure == "timeout")
    if failure == "crash":
        assert worker.proc.returncode == 7


def test_worker_refuses_missing_hwnd_before_wgc_initializes(tmp_path):
    import capture_m22 as cap

    # Probe only our own short-lived interpreter with a null HWND.
    cmd = [sys.executable, "-B", str(Path(cap.__file__)), "--wgc-worker"]
    with subprocess.Popen([sys.executable, "-B", "-c", "input()"], stdin=subprocess.PIPE) as target:
        try:
            with pytest.raises(RuntimeError, match="WGC helper exit"):
                with cap._Worker(cmd, tmp_path / "absent") as worker:
                    worker.send(dict(hwnd=0, pid=target.pid, thread=0, created=cap._birth(target),
                                     exe=sys.executable, cursor=False, log=str(tmp_path/"absent.jsonl")))
                    worker.receive("ready", timeout=5)
        finally:
            target.communicate(b"\n", timeout=5)
    assert b"HWND absent" in (tmp_path / "absent.stderr").read_bytes()
    assert not (tmp_path / "absent.jsonl").read_bytes()


def test_pytest_does_not_load_native_wgc_in_its_own_process(tmp_path, monkeypatch):
    from types import SimpleNamespace
    import capture_m22

    monkeypatch.delenv("GENESIS_WGC_IN_PROCESS", raising=False)
    target = SimpleNamespace(pid=999, args=["Genesis.exe", "--out", str(tmp_path)])
    monkeypatch.setattr(capture_m22.WindowCapture, "_owner", lambda self: 42)
    monkeypatch.setattr(capture_m22, "native_capture", lambda: pytest.fail("WGC in long process"))

    def refuse_worker(*args, **kwargs):
        raise OSError("worker creation failed")

    monkeypatch.setattr("subprocess.Popen", refuse_worker)
    with pytest.raises(OSError, match="worker creation failed"):
        with capture_m22.WindowCapture(78, target):
            pytest.fail("worker failure must stop capture")


def test_native_worker_checks_live_dll_before_even_an_idle_frame(monkeypatch):
    from types import SimpleNamespace
    import capture_m22 as cap

    monkeypatch.setattr(cap._NativeCapture, "_owner", lambda self: 42)
    obj = cap._NativeCapture(42, SimpleNamespace(_handle=8))
    obj._paths = {1234: "expected/world.dll"}
    obj._stopping, obj._callbacks, obj._late = False, 0, 0
    monkeypatch.setattr(cap, "_module_path", lambda *args: "changed/world.dll")
    stop = [False]
    obj._frame(None, 0, 0, 0, stop, 0)
    assert stop[0] and obj.closed.is_set() and obj.stop_reason == "WGC live module changed"
    obj._frame(None, 0, 0, 0, stop, 1)
    assert obj._late == 1 and obj._image is None
