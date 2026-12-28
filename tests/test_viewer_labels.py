"""Exercise the desktop client's actual ImGui layout without a display."""

from pathlib import Path
import subprocess


def test_wrapped_rows_and_viewport_labels() -> None:
    viewer = Path(__file__).resolve().parents[1] / "build" / "world_viewer"
    subprocess.run([str(viewer / "viewer_labels_contract.exe")], cwd=viewer, check=True, timeout=30)
