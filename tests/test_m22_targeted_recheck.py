"""Unit tests for the selective, provenance-verified M2.2 targeted recheck runner (T1/T2/T3)."""
from __future__ import annotations

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import recheck_m22_targeted as targeted  # noqa: E402


def _wire(obj) -> str:
    return json.dumps(obj, ensure_ascii=False, separators=(",", ":"))


def _make_baselines(tmp_path: Path) -> tuple[Path, Path]:
    base_explicit = tmp_path / "base_explicit"
    base_explicit.mkdir()
    events = [
        {"event_number": i, "event": "present", "sample_mode": True, "hinge_outside_part": False}
        for i in range(1, 20)
    ]
    events[6] = {"event_number": 7, "event": "ready", "sample_mode": True, "delay_result_ms": 0}
    events[18] = {"event_number": 19, "event": "start", "design_state": "hinged"}
    (base_explicit / "events.jsonl").write_bytes(
        b"".join((_wire(r) + "\r\n").encode("utf-8") for r in events)
    )
    doc = {
        "revision": 1,
        "state": "hinged",
        "sample_mode": True,
        "hinge_outside_part": False,
        "design_fingerprint": "1" * 64,
        "simulation_fingerprint": "2" * 64,
        "experiment_fingerprint": "3" * 64,
        "design": {
            "part": {"id": "example-01"},
            "hinge": {"id": "pin-01", "part_id": "example-01", "pivot_mm": [60, 15, 0], "axis": [0, 0, 1]},
        },
    }
    (base_explicit / "design-r1.json").write_bytes(_wire(doc).encode("utf-8"))
    (base_explicit / "input.json").write_bytes(b"{}")

    base_delay = tmp_path / "base_delay"
    base_delay.mkdir()
    d_events = [{"event_number": i, "event": "present", "sample_mode": False} for i in range(1, 10)]
    d_events[6] = {"event_number": 7, "event": "ready", "sample_mode": False, "delay_result_ms": 900}
    (base_delay / "events.jsonl").write_bytes(
        b"".join((_wire(r) + "\n").encode("utf-8") for r in d_events)
    )
    return base_explicit, base_delay


def test_materialize_mutation_supports_a9_and_r8_nested_paths_and_preserves_baseline(tmp_path):
    base_explicit, base_delay = _make_baselines(tmp_path)
    before_base = targeted.tree_hashes(base_explicit)

    for name in (
        "hinge-outside",
        "hinge-part-id",
        "design-fingerprint-missing",
        "start-absent",
        "start-empty",
        "design-mode",
        "present-no-mode",
    ):
        dest = tmp_path / f"mut-{name}"
        delta = targeted.materialize_mutation(base_explicit, dest, name)
        assert delta["before_sha256"] != delta["after_sha256"]
        assert delta["other_changes"] == []
        assert targeted.tree_hashes(base_explicit) == before_base
        if name == "hinge-outside":
            assert delta["field_path"] == "hinge_outside_part"
            assert delta["before_type"] == "bool" and delta["before_value"] is False
            assert delta["after_type"] == "bool" and delta["after_value"] is True
        elif name == "hinge-part-id":
            assert delta["field_path"] == "design.hinge.part_id"
            assert delta["before_value"] == "example-01" and delta["after_value"] == "example-02"
        elif name == "design-fingerprint-missing":
            assert delta["field_path"] == "design_fingerprint"
            assert delta["before_type"] == "str" and delta["before_value"] == "1" * 64
            assert delta["after_type"] == "absent" and delta["after_value"] == "<absent>"
        elif name == "present-no-mode":
            assert delta["line_number"] == 1 and delta["event_number"] == 1
            assert delta["after_type"] == "absent"

    before_delay = targeted.tree_hashes(base_delay)
    delta990 = targeted.materialize_mutation(base_delay, tmp_path / "mut-delay-990", "delay-990")
    assert delta990["line_number"] == 7 and delta990["event_number"] == 7
    assert delta990["before_type"] == "int" and delta990["before_value"] == 900
    assert delta990["after_type"] == "int" and delta990["after_value"] == 990
    assert targeted.tree_hashes(base_delay) == before_delay


def test_t1_evidence_root_rejects_round9_mislocated_event10_probe(tmp_path):
    """Exact Round-9 tool-probe regression: #1 intact and #10 missing sample_mode must fail resolve_inputs."""
    base_explicit, base_delay = _make_baselines(tmp_path)
    ev_root = tmp_path / "ev_root"
    shutil.copytree(base_explicit, ev_root / "delivery/inputs/last-good")
    shutil.copytree(base_delay, ev_root / "protocol/delay-900")

    # Build a mislocated present-no-mode where event #1 is intact and event #10 deletes sample_mode!
    bad_mut = ev_root / "extra/data/present-no-mode"
    shutil.copytree(base_explicit, bad_mut)
    lines = (bad_mut / "events.jsonl").read_bytes().splitlines(keepends=True)
    row10 = json.loads(lines[9])
    assert row10["event"] == "present" and row10["event_number"] == 10
    row10.pop("sample_mode")
    lines[9] = (_wire(row10) + "\r\n").encode("utf-8")
    (bad_mut / "events.jsonl").write_bytes(b"".join(lines))

    with pytest.raises(ValueError, match=r"event_number|line.*10"):
        targeted.resolve_inputs(
            ev_root, None, None, tmp_path / "work",
            needed_inputs={"last-good", "present-no-mode"},
        )


def test_t2_selection_catalog_a9_12_and_r8_13_with_deduped_positive():
    a9 = targeted.select_plan(groups=["a9"])
    assert len(a9["selected_real_ids"]) == 12
    assert set(a9["selected_real_ids"]) == {
        "last-good-P", "last-good-V", "last-good-L",
        "hinge-outside-P", "hinge-outside-V", "hinge-outside-L",
        "hinge-part-id-P", "hinge-part-id-V", "hinge-part-id-L",
        "design-fingerprint-missing-P", "design-fingerprint-missing-V", "design-fingerprint-missing-L",
    }
    assert "start-absent-P" in a9["unselected_real_ids"]
    assert "delay-990-P" in a9["unselected_real_ids"]

    r8 = targeted.select_plan(groups=["r8"])
    assert len(r8["selected_real_ids"]) == 13
    assert {"last-good-P", "last-good-V", "last-good-L", "delay-990-P"} <= set(r8["selected_real_ids"])

    # Entry filtering
    only_v = targeted.select_plan(groups=["a9"], entries=["V"])
    assert set(only_v["selected_real_ids"]) == {
        "last-good-V", "hinge-outside-V", "hinge-part-id-V", "design-fingerprint-missing-V",
    }
    assert "last-good-P" in only_v["unselected_real_ids"]


def test_t3_provenance_wrapper_captures_real_loaded_modules_and_isolates_pythonpath(tmp_path):
    """Subprocess wrapper records ONLY truly imported modules and blocks external PYTHONPATH pollution."""
    good_scripts = tmp_path / "expected_scripts"
    good_scripts.mkdir()
    (good_scripts / "helper_used.py").write_text("VALUE = 'expected'\n", encoding="utf-8")
    (good_scripts / "helper_unused.py").write_text("VALUE = 'never_imported'\n", encoding="utf-8")
    entry_script = good_scripts / "entry.py"
    entry_script.write_text(
        "import helper_used, sys\nprint(helper_used.VALUE)\nsys.exit(0)\n",
        encoding="utf-8",
    )

    rogue_dir = tmp_path / "rogue_checkout"
    rogue_dir.mkdir()
    (rogue_dir / "helper_used.py").write_text("VALUE = 'ROGUE'\n", encoding="utf-8")

    prov = tmp_path / "prov.json"
    env = dict(os.environ)
    env["PYTHONPATH"] = str(rogue_dir)  # Must be ignored by -I and isolated_env!
    proc = subprocess.run(
        [sys.executable, "-I", "-B", "-X", "utf8", "-c", targeted._PROVENANCE_WRAPPER,
         str(entry_script), str(prov)],
        cwd=str(rogue_dir),
        env=env,
        capture_output=True, text=True, encoding="utf-8",
    )
    assert proc.returncode == 0
    assert proc.stdout.strip() == "expected"
    loaded = json.loads(prov.read_text(encoding="utf-8"))
    assert "__main__" in loaded
    assert "helper_used" in loaded
    assert "helper_unused" not in loaded  # Never fabricated or force-imported!
    assert Path(loaded["helper_used"]["path"]).resolve() == (good_scripts / "helper_used.py").resolve()
    targeted.verify_loaded_modules(loaded, allowed_roots=[good_scripts], required_modules=["__main__", "helper_used"])

    # Tampered SHA-256 must fail provenance verification.
    tampered = json.loads(json.dumps(loaded))
    tampered["helper_used"]["sha256"] = "0" * 64
    with pytest.raises(ValueError, match=r"SHA-256 mismatch"):
        targeted.verify_loaded_modules(tampered, allowed_roots=[good_scripts], required_modules=["helper_used"])


def test_t3_partial_execution_and_unexpected_failure_persist_receipt_and_clean_temp(tmp_path, monkeypatch):
    """When case #2 fails with --fail-fast, case #1 & #2 receipts + remaining not_executed are persisted."""
    base_explicit, _ = _make_baselines(tmp_path)
    # Build minimal valid client dir and fake verify_kit.
    client_dir = tmp_path / "client"
    client_dir.mkdir()
    for name in ("Genesis.exe", "world.dll", "world_release.exe"):
        (client_dir / name).write_bytes(name.encode())
    ver = {
        "product": "Genesis M2.2",
        "commit": "deadbeef",
        "file_count": 3,
        "sha256": {n: targeted.digest(client_dir / n) for n in ("Genesis.exe", "world.dll", "world_release.exe")},
    }
    (client_dir / "version.json").write_text(_wire(ver), encoding="utf-8")
    kit_dir = tmp_path / "kit"
    kit_dir.mkdir()
    monkeypatch.setattr(targeted, "verify_kit", lambda _k: None)

    call_n = 0

    def fake_run_real_entry(spec, source_dir, case_dir, **kwargs):
        nonlocal call_n
        call_n += 1
        if call_n == 1:
            return {
                "id": spec["id"], "entry": spec["entry"], "expect_ok": spec["expect_ok"],
                "verdict": "passed_positive", "passed": True, "error": None,
            }
        return {
            "id": spec["id"], "entry": spec["entry"], "expect_ok": spec["expect_ok"],
            "verdict": "unexpected_accept", "passed": False, "error": "simulated unexpected accept",
        }

    monkeypatch.setattr(targeted, "run_real_entry", fake_run_real_entry)
    out_path = tmp_path / "partial.json"
    rc = targeted.main([
        "--out", str(out_path),
        "--baseline-explicit", str(base_explicit),
        "--client", str(client_dir),
        "--kit", str(kit_dir),
        "--group", "a9",
        "--entry", "P",
        "--cited-prior", "R9:R8-3-delay-990",
        "--fail-fast",
    ])
    assert rc == 1
    assert out_path.is_file()
    saved = json.loads(out_path.read_text(encoding="utf-8"))
    assert saved["runner_status"] == "failed"
    assert "fail-fast" in saved["runner_error"]
    assert saved["counts"]["selected_total"] == 4
    assert saved["counts"]["executed_total"] == 2
    assert saved["counts"]["failed"] == 1
    assert saved["counts"]["not_executed_total"] == 2
    assert saved["status_breakdown"]["cited_prior_evidence"] == ["R9:R8-3-delay-990"]
    assert len(saved["real_entry_runs"]) == 2
    assert saved["real_entry_runs"][0]["verdict"] == "passed_positive"
    assert saved["real_entry_runs"][1]["verdict"] == "unexpected_accept"
    assert len(saved["status_breakdown"]["not_executed"]) == 2


def test_t1_real_delta_rejects_mislocated_multi_wrong_field_noop_null_and_bool_vs_int(tmp_path):
    base, _ = _make_baselines(tmp_path)
    spec = targeted.MUTATIONS["present-no-mode"]

    good = tmp_path / "good"
    delta = targeted.materialize_mutation(base, good, "present-no-mode")
    assert delta["line_number"] == 1 and delta["event_number"] == 1
    base_lines = (base / "events.jsonl").read_bytes().splitlines(keepends=True)
    good_lines = (good / "events.jsonl").read_bytes().splitlines(keepends=True)
    assert good_lines[1:] == base_lines[1:]
    assert good_lines[0].endswith(b"\r\n")

    # Event #1 intact, #10 missing sample_mode -> rejected.
    bad10 = tmp_path / "bad10"
    shutil.copytree(base, bad10)
    lines = (bad10 / "events.jsonl").read_bytes().splitlines(keepends=True)
    row10 = json.loads(lines[9])
    row10.pop("sample_mode")
    lines[9] = (_wire(row10) + "\r\n").encode("utf-8")
    (bad10 / "events.jsonl").write_bytes(b"".join(lines))
    with pytest.raises(ValueError, match=r"event_number|line|10"):
        targeted.verify_mutation_delta(base, bad10, "present-no-mode", spec)

    # Both #1 and #10 missing -> rejected (multi-line mutation).
    both = tmp_path / "both"
    shutil.copytree(good, both)
    lines = (both / "events.jsonl").read_bytes().splitlines(keepends=True)
    lines[9] = (bad10 / "events.jsonl").read_bytes().splitlines(keepends=True)[9]
    (both / "events.jsonl").write_bytes(b"".join(lines))
    with pytest.raises(ValueError, match=r"2 lines|expected exactly 1"):
        targeted.verify_mutation_delta(base, both, "present-no-mode", spec)

    # Wrong field modified on #1 -> rejected.
    wrong_field = tmp_path / "wrong_field"
    shutil.copytree(base, wrong_field)
    lines = (wrong_field / "events.jsonl").read_bytes().splitlines(keepends=True)
    row1 = json.loads(lines[0])
    row1["extra"] = 1
    lines[0] = (_wire(row1) + "\r\n").encode("utf-8")
    (wrong_field / "events.jsonl").write_bytes(b"".join(lines))
    with pytest.raises(ValueError, match=r"field|extra"):
        targeted.verify_mutation_delta(base, wrong_field, "present-no-mode", spec)

    # File touched (formatting only) without semantic field change -> rejected.
    noop = tmp_path / "noop"
    shutil.copytree(base, noop)
    lines = (noop / "events.jsonl").read_bytes().splitlines(keepends=True)
    lines[0] = lines[0].replace(b":", b": ")
    (noop / "events.jsonl").write_bytes(b"".join(lines))
    with pytest.raises(ValueError, match=r"0|semantic"):
        targeted.verify_mutation_delta(base, noop, "present-no-mode", spec)

    # Null != <absent> and int 0 != bool False.
    null_case = tmp_path / "null_case"
    shutil.copytree(base, null_case)
    lines = (null_case / "events.jsonl").read_bytes().splitlines(keepends=True)
    row1 = json.loads(lines[0])
    row1["sample_mode"] = None
    lines[0] = (_wire(row1) + "\r\n").encode("utf-8")
    (null_case / "events.jsonl").write_bytes(b"".join(lines))
    with pytest.raises(ValueError, match=r"absent|null|None"):
        targeted.verify_mutation_delta(base, null_case, "present-no-mode", spec)

    int_case = tmp_path / "int_case"
    shutil.copytree(base, int_case)
    doc = json.loads((int_case / "design-r1.json").read_bytes())
    doc["sample_mode"] = 0
    (int_case / "design-r1.json").write_bytes(_wire(doc).encode("utf-8"))
    with pytest.raises(ValueError, match=r"int|False|0"):
        targeted.verify_mutation_delta(base, int_case, "design-mode", targeted.MUTATIONS["design-mode"])


def test_t1_exact_event_number_boundary_and_single_line_matching():
    targeted.assert_first_mismatch(
        "session 55-1 input event 1: present.sample_mode expected True, actual <missing>",
        {"event_number": 1, "patterns": [r"present\.sample_mode", r"\bTrue\b", r"<missing>"], "forbid": [r"delay_result_ms"]},
        "ok1",
    )
    for wrong_line, exp_ev in [
        ("session 55-1 input event 10: present.sample_mode expected True, actual <missing>", 1),
        ("session 55-1 input event 11: present.sample_mode expected True, actual <missing>", 1),
        ("session 55-1 input event 190: start.design_state expected 'hinged', actual <missing>", 19),
        ("session 55-1 input event 70: ready.delay_result_ms expected 0", 7),
    ]:
        with pytest.raises(ValueError, match=r"event_number"):
            targeted.assert_first_mismatch(wrong_line, {"event_number": exp_ev}, "wrong-ev")

    stitched = "line one event 1: unrelated\nline two: present.sample_mode expected True, actual <missing>"
    with pytest.raises(ValueError, match=r"single line"):
        targeted.assert_first_mismatch(
            stitched,
            {"event_number": 1, "patterns": [r"present\.sample_mode", r"True", r"<missing>"]},
            "no-stitch",
        )

    with pytest.raises(ValueError, match=r"disallowed"):
        targeted.assert_first_mismatch("KeyError: 'design_fingerprint'", {"patterns": [r"design_fingerprint"]}, "no-keyerror")

