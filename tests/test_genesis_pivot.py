"""Opt-in smoke test for a real pointer drag on the DX12 client."""

import json
import math
import os
import time
from pathlib import Path

import pytest

pytestmark = pytest.mark.skipif(os.getenv("GENESIS_WINDOW") != "1", reason="requires visible DX12 desktop")


def test_drag_changes_the_next_release(tmp_path, monkeypatch):
    monkeypatch.syspath_prepend(str(Path(__file__).resolve().parents[1] / "scripts"))
    from exercise_viewer import DOWN, LEFT, MOVE, UP, launch, project

    with launch(tmp_path, "drag") as window:
        window.send(DOWN, ord("1"))
        window.send(UP, ord("1"))
        camera = window.wait("present", at=[0, 0, 1])
        pin = project(camera, (-20, -15, 0))
        target = project(camera, (40, -15, 0))
        window.send(LEFT, 1, pin)
        for i in range(1, 11):
            window.send(MOVE, 1, (round(pin[0] + i * (target[0] - pin[0]) / 10), pin[1]))
            time.sleep(0.025)
        window.send(LEFT + 1, 0, target)
        window.complete()
        result = json.loads((window.folder / "run-1.json").read_bytes())
        (record,) = result["records"]
        mm_per_pixel = -2000 * camera["eye"][2] * math.tan(camera["fov"] / 2) / camera["height"]
        expected = [60 + (target[0] - pin[0]) * mm_per_pixel, 15, 0]
        assert record["design"]["hinge"]["pivot_mm"] == pytest.approx(expected, abs=1e-4)
        assert record["initial_alpha_rad_s2"] > 0
        assert record["snapshots"][0]["omega_rad_s"] == 0
        assert record["snapshots"][-1]["time_us"] == 1_000_000
