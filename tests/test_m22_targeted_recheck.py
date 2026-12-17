"""Unit tests for the reusable targeted M2.2 recheck runner."""
import json
from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import recheck_m22_targeted as targeted


def test_materialize_mutation_changes_only_target_file_and_preserves_baseline(tmp_path):
    base_explicit = tmp_path / "base_explicit"
    base_explicit.mkdir()
    events = [{"event_number": i, "event": "present", "sample_mode": True} for i in range(1, 20)]
    events[6] = {"event_number": 7, "event": "ready", "sample_mode": True, "delay_result_ms": 0}
    events[18] = {"event_number": 19, "event": "start", "design_state": "hinged"}
    (base_explicit / "events.jsonl").write_text(
        "\n".join(json.dumps(r, separators=(",", ":")) for r in events) + "\n", encoding="utf-8"
    )
    (base_explicit / "design-r1.json").write_text(
        json.dumps({"revision": 1, "state": "hinged", "sample_mode": True}, separators=(",", ":")),
        encoding="utf-8",
    )
    (base_explicit / "input.json").write_text("{}", encoding="utf-8")

    before_base = targeted.tree_hashes(base_explicit)

    for name in ("start-absent", "start-empty", "design-mode", "present-no-mode"):
        dest = tmp_path / f"mut-{name}"
        delta = targeted.materialize_mutation(base_explicit, dest, name)
        assert delta["before_sha256"] != delta["after_sha256"]
        assert targeted.tree_hashes(base_explicit) == before_base
        if name == "start-absent":
            row19 = json.loads((dest / "events.jsonl").read_text(encoding="utf-8").splitlines()[18])
            assert "design_state" not in row19
        elif name == "start-empty":
            row19 = json.loads((dest / "events.jsonl").read_text(encoding="utf-8").splitlines()[18])
            assert row19["design_state"] == "empty"
        elif name == "design-mode":
            doc = json.loads((dest / "design-r1.json").read_text(encoding="utf-8"))
            assert doc["sample_mode"] is False
        elif name == "present-no-mode":
            row1 = json.loads((dest / "events.jsonl").read_text(encoding="utf-8").splitlines()[0])
            assert "sample_mode" not in row1

    base_delay = tmp_path / "base_delay"
    base_delay.mkdir()
    d_events = [{"event_number": i, "event": "present", "sample_mode": False} for i in range(1, 10)]
    d_events[6] = {"event_number": 7, "event": "ready", "sample_mode": False, "delay_result_ms": 900}
    (base_delay / "events.jsonl").write_text(
        "\n".join(json.dumps(r, separators=(",", ":")) for r in d_events) + "\n", encoding="utf-8"
    )
    before_delay = targeted.tree_hashes(base_delay)
    delta990 = targeted.materialize_mutation(base_delay, tmp_path / "mut-delay-990", "delay-990")
    assert delta990["before_value"] == 900 and delta990["after_value"] == 990
    assert targeted.tree_hashes(base_delay) == before_delay
    row7 = json.loads((tmp_path / "mut-delay-990/events.jsonl").read_text(encoding="utf-8").splitlines()[6])
    assert row7["delay_result_ms"] == 990


def test_real_entry_spec_matrix_covers_required_13_cases_and_deduped_positive():
    ids = [s["id"] for s in targeted.REAL_ENTRY_SPECS]
    assert len(ids) == 13
    assert sum(1 for s in targeted.REAL_ENTRY_SPECS if s["expect_ok"]) == 3
    assert sum(1 for s in targeted.REAL_ENTRY_SPECS if not s["expect_ok"]) == 10
    assert {"last-good-P", "last-good-V", "last-good-L"} <= set(ids)
    assert {"start-absent-P", "start-absent-V", "start-absent-L"} <= set(ids)
    assert {"start-empty-P", "start-empty-V", "start-empty-L"} <= set(ids)
    assert {"design-mode-P", "design-mode-V", "design-mode-L"} <= set(ids)
    assert "delay-990-P" in ids
