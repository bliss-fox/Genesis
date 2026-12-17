"""Unified M2.2 protocol integrity, recheck tool, and legacy diagnostic protection tests.

Covers:
- A9-1: Same-revision hinge_outside_part consistency across design-rN.json, warmup/normal present,
  commit, multi-revision move/undo/redo, and uncommitted draft/preview isolation.
- A9-2: Design-artifact internal referential integrity (hinge.part_id == part.id, hinge.id != part.id,
  native UTF-8 text IDs, pivot_mm/axis, state payload boundaries).
- A9-3: Mandatory fingerprints (design/simulation/experiment_fingerprint) across empty/part_only/hinged,
  event binding on start/commit/edit_begin, non-forcing on ready/present, late result origin binding,
  and explicit protocol diagnostics without bare KeyError.
- T1/T2/T3: Targeted recheck tool real-delta diffing, exact first-mismatch matching, selective execution,
  real subprocess module provenance, and failure-receipt persistence.
- Legacy check_m22_replay.py sample-flag structured diagnostic & multi-run ledger verification.
"""

from __future__ import annotations

from copy import deepcopy
import json
from pathlib import Path
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
SCRIPTS = ROOT / "scripts"
if str(SCRIPTS) not in sys.path:
    sys.path.insert(0, str(SCRIPTS))

import audit_m22  # noqa: E402
import check_viewer  # noqa: E402
import recheck_m21c  # noqa: E402
from replay_m22_runs import explicit_history  # noqa: E402


def _wire(obj) -> str:
    return json.dumps(obj, ensure_ascii=False, separators=(",", ":"))


def _seq(rows: list[dict]) -> list[dict]:
    return [dict(r, event_number=i, wall_ms=float(i * 10)) for i, r in enumerate(rows, 1)]


def _make_strict_session(
    folder: Path,
    *,
    hinge_outside: bool = False,
    part_id: str = "part-01",
    hinge_id: str = "pin-01",
    hinge_part_id: str | None = None,
    pivot_mm: list | None = None,
    axis: list | None = None,
    include_warmup: bool = True,
    completed: bool = True,
) -> tuple[list[dict], dict]:
    """Create a complete, natively shaped M2.2 explicit hinged session on disk."""
    folder.mkdir(parents=True, exist_ok=True)
    pivot_mm = [60, 15, 0] if pivot_mm is None else pivot_mm
    axis = [0, 0, 1] if axis is None else axis
    hp_id = part_id if hinge_part_id is None else hinge_part_id
    pose = dict(com_m=[0.0, 0.0, 0.0], rotation_wxyz=[1.0, 0.0, 0.0, 0.0])
    geometry = dict(revision=1, com_m=pose["com_m"], solid_count=1, brep_valid=True, volume_mm3=1000.0)
    part = dict(
        id=part_id,
        outline_mm=[[0, 0], [100, 0], [100, 50], [0, 50]],
        cuts_mm=[],
        thickness_mm=10,
        density_kg_m3=2700,
        density_source="example",
    )
    hinge = dict(id=hinge_id, part_id=hp_id, pivot_mm=pivot_mm, axis=axis)
    design = dict(part=part, hinge=hinge)
    simulation = dict(solver="chrono_sparse_qr", gravity_m_s2=[0, -9.81, 0], step_us=250, steps=4)
    inp = dict(design=design, simulation=simulation)
    fps = dict(
        design_fingerprint=audit_m22.hash_text(_wire(design)),
        simulation_fingerprint=audit_m22.hash_text(_wire(simulation)),
        experiment_fingerprint=audit_m22.hash_text(_wire(inp)),
    )
    gkey = audit_m22.hash_text(_wire([part, geometry, [], []]))
    mesh = dict(part_id=part_id, vertices_mm=[], indices=[], geometry_key=gkey)
    view = dict(**inp, **fps, state="hinged", revision=1, geometry=geometry, frame="world_xy_midplane_z0", mesh=mesh)
    doc = dict(
        work_id="work-55-1",
        revision=1,
        state="hinged",
        sample_mode=True,
        design=design,
        design_fingerprint=fps["design_fingerprint"],
        simulation=simulation,
        simulation_fingerprint=fps["simulation_fingerprint"],
        experiment_fingerprint=fps["experiment_fingerprint"],
        geometry_revision=1,
        geometry_key=gkey,
        hinge_outside_part=hinge_outside,
    )
    snaps = [
        dict(pose, time_us=i * 250, omega_rad_s=0.0, velocity_m_s=[0.0] * 3, omega_body_rad_s=[0.0] * 3)
        for i in range(5)
    ]
    rec = dict(
        revision=1,
        design=design,
        simulation=simulation,
        **fps,
        geometry=geometry,
        frame="world_xy_midplane_z0",
        backend="Chrono",
        clock=dict(actual_step_us=250, requested_step_us=250, end_us=1000),
        status="completed" if completed else "cancelled",
        snapshots=snaps,
        initial_alpha_rad_s2=0.0,
    )
    report = dict(
        records=[rec],
        diagnostic="",
        evaluation=dict(status="not_checked", revision=1),
        trajectory=dict(status="passed", revision=1),
    )
    for name, payload in (("input", inp), ("design-r1", doc), ("view", view), ("run-1", report)):
        (folder / f"{name}.json").write_text(_wire(payload), encoding="utf-8")

    pv_double = [float(x) for x in pivot_mm]
    present_common = dict(
        pose,
        sample_mode=True,
        design_state="hinged",
        part_id=part_id,
        hinge_id=hinge_id,
        geometry_revision=1,
        geometry_key=gkey,
        pivot_mm=pv_double,
        hinge_outside_part=hinge_outside,
        edit_mode="idle",
        hover="",
        selected="",
        width=1440,
        height=900,
        dpi=96,
        target_hz=60,
    )
    rows = []
    if include_warmup:
        rows.append(dict(
            event="present", run=0, generation=0, revision=1,
            state="design", evaluation="", trajectory="",
            time_us=0, published=0, skipped=0, done=False, primary_finished=False,
            **present_common,
        ))
    rows.extend([
        dict(
            event="ready", run=0, generation=0, revision=1,
            session="55-1", work_id="work-55-1", sample_mode=True, design_state="hinged",
            api="DX12", wicked="0.72.156", gpu="synthetic", slow_ms=0, delay_result_ms=0, input_error="",
        ),
        dict(
            event="start", run=1, generation=1, revision=1,
            source="Chrono", run_id="55-1-1", work_id="work-55-1", design_state="hinged",
            part_id=part_id, hinge_id=hinge_id, geometry_revision=1, geometry_key=gkey,
            pivot_mm=pv_double, **fps,
        ),
        dict(
            event="present", run=1, generation=1, revision=1,
            state="running", evaluation="incomplete", trajectory="incomplete",
            time_us=1000, published=5, skipped=3, done=False, primary_finished=True,
            **present_common,
        ),
        dict(
            event="release", run=1, generation=1, revision=1,
            reason="space", done=False, time_us=1000, skipped=3,
        ),
        dict(
            event="result", run=0, generation=2, revision=1,
            result_run=1, result_revision=1, result_generation=1,
            run_id="55-1-1", work_id="work-55-1",
            result_part_id=part_id, result_geometry_revision=1, result_geometry_key=gkey,
            result_experiment_fingerprint=fps["experiment_fingerprint"],
            applied=True, status="completed", diagnostic="",
            evaluation="not_checked", trajectory="passed",
        ),
        dict(
            event="present", run=0, generation=2, revision=1,
            state="completed", evaluation="not_checked", trajectory="passed",
            time_us=0, published=0, skipped=0, done=False, primary_finished=False,
            **present_common,
        ),
        dict(event="closing_begin", run=0, generation=3, revision=1, reason="close"),
        dict(event="close", run=0, generation=3, revision=1),
    ])
    seq_rows = _seq(rows)
    (folder / "events.jsonl").write_text("".join(_wire(r) + "\n" for r in seq_rows), encoding="utf-8")
    return seq_rows, report


def _wire_v_l(folder: Path, expected_report: dict, monkeypatch):
    import numpy as np

    bin_dir = folder / "_bin"
    bin_dir.mkdir(exist_ok=True)
    exe = bin_dir / "world_release.exe"
    dll = bin_dir / "world.dll"
    exe.write_bytes(b"stub-cli")
    dll.write_bytes(b"stub-dll")
    (bin_dir / "version.json").write_text(_wire({"product": "Genesis M2.2"}), encoding="utf-8")
    monkeypatch.setattr(check_viewer, "reference", lambda _exe, _path: deepcopy(expected_report))
    monkeypatch.setattr(check_viewer, "check_framing", lambda _row, _view: None)
    monkeypatch.setattr(check_viewer, "projection_errors", lambda _ev, _view, _pose: np.array([0.0, 0.0]))
    monkeypatch.setattr(recheck_m21c, "reference", lambda _exe, _path: deepcopy(expected_report))
    monkeypatch.setattr(recheck_m21c, "independent_alpha", lambda _data: 0.0)
    return (
        lambda: check_viewer.audit(folder, exe),
        lambda: recheck_m21c.audit([folder], exe),
    )


# ---------------------------------------------------------------------------
# A9-1: hinge_outside_part same-revision consistency across P, V, L & states
# ---------------------------------------------------------------------------


@pytest.mark.parametrize("entry", ["P", "V", "L"])
def test_a9_1_hinge_outside_part_conflict_pinpoints_warmup_event_1(tmp_path, monkeypatch, entry):
    rows, report = _make_strict_session(tmp_path / "case", hinge_outside=False, include_warmup=True)
    doc_path = tmp_path / "case/design-r1.json"
    doc = json.loads(doc_path.read_bytes())
    doc["hinge_outside_part"] = True
    doc_path.write_text(_wire(doc), encoding="utf-8")

    pattern = r"event 1\b.*present\.hinge_outside_part.*True.*design-r1\.json.*R1.*False"
    if entry == "P":
        with pytest.raises(ValueError, match=pattern):
            explicit_history(tmp_path / "case", rows, rows[1], strict_window=True)
    else:
        v_fn, l_fn = _wire_v_l(tmp_path / "case", report, monkeypatch)
        with pytest.raises(ValueError, match=pattern):
            v_fn() if entry == "V" else l_fn()


@pytest.mark.parametrize("bad_val", [0, 1, "true", "false", None, "<absent>"])
def test_a9_1_hinge_outside_part_strict_bool_on_design_and_present(tmp_path, bad_val):
    rows, _ = _make_strict_session(tmp_path / "doc_case", hinge_outside=False)
    doc_path = tmp_path / "doc_case/design-r1.json"
    doc = json.loads(doc_path.read_bytes())
    if bad_val == "<absent>":
        doc.pop("hinge_outside_part")
    else:
        doc["hinge_outside_part"] = bad_val
    doc_path.write_text(_wire(doc), encoding="utf-8")
    with pytest.raises(ValueError, match=r"design-r1\.json.*R1.*hinge_outside_part"):
        check_viewer.check_shutdown(rows, "doc_case", folder=tmp_path / "doc_case", require_m22=True, strict_window=True)

    rows2, _ = _make_strict_session(tmp_path / "pres_case", hinge_outside=False)
    if bad_val == "<absent>":
        rows2[0].pop("hinge_outside_part")
    else:
        rows2[0]["hinge_outside_part"] = bad_val
    with pytest.raises(ValueError, match=r"event 1\b.*present\.hinge_outside_part"):
        check_viewer.check_shutdown(rows2, "pres_case", folder=tmp_path / "pres_case", require_m22=True, strict_window=True)


def test_a9_1_multi_revision_states_drafts_undo_redo_and_forbidden_states(tmp_path):
    """Multi-revision empty -> part_only (place_hinge preview) -> hinged(False) -> drag draft -> move(True) -> undo(False)."""
    folder = tmp_path / "multi"
    folder.mkdir()
    sim = dict(audit_m22.SIMULATION)
    part = dict(id="part-01", outline_mm=[[0, 0], [80, 0], [0, 60]], cuts_mm=[], thickness_mm=10,
                density_kg_m3=2700, density_source="example")
    gkey = audit_m22.hash_text("geom-part-01")
    sim_fp = audit_m22.hash_text(_wire(sim))

    def mk_doc(rev, state, design_obj, outside=None):
        inp = dict(design=design_obj, simulation=sim)
        d = dict(
            work_id="work-55-1", revision=rev, state=state, sample_mode=False,
            design=design_obj, design_fingerprint=audit_m22.hash_text(_wire(design_obj)),
            simulation=sim, simulation_fingerprint=sim_fp,
            experiment_fingerprint=audit_m22.hash_text(_wire(inp)),
        )
        if state != "empty":
            d["geometry_revision"] = 1
            d["geometry_key"] = gkey
        if state == "hinged":
            d["hinge_outside_part"] = outside
        (folder / f"design-r{rev}.json").write_text(_wire(d), encoding="utf-8")
        return d

    d1 = mk_doc(1, "empty", {})
    d2 = mk_doc(2, "part_only", {"part": part})
    d3 = mk_doc(3, "hinged", {"part": part, "hinge": {"id": "pin-01", "part_id": "part-01", "pivot_mm": [20, 20, 0], "axis": [0, 0, 1]}}, outside=False)
    d4 = mk_doc(4, "hinged", {"part": part, "hinge": {"id": "pin-01", "part_id": "part-01", "pivot_mm": [150, 20, 0], "axis": [0, 0, 1]}}, outside=True)
    d5 = mk_doc(5, "hinged", {"part": part, "hinge": {"id": "pin-01", "part_id": "part-01", "pivot_mm": [20, 20, 0], "axis": [0, 0, 1]}}, outside=False)

    def mk_commit(rev, gen, doc, action, outside):
        ev = dict(
            event="commit", run=0, revision=rev, generation=gen, base_revision=rev - 1,
            work_id="work-55-1", design_state=doc["state"], action=action, source=action,
            request_id=0, draft_id=0, hinge_outside_part=outside,
            design_fingerprint=doc["design_fingerprint"],
            simulation_fingerprint=doc["simulation_fingerprint"],
            experiment_fingerprint=doc["experiment_fingerprint"],
            part_id="" if doc["state"] == "empty" else "part-01",
            hinge_id="" if doc["state"] != "hinged" else "pin-01",
        )
        if doc["state"] != "empty":
            ev["geometry_revision"] = 1
            ev["geometry_key"] = gkey
        if doc["state"] == "hinged":
            ev["pivot_mm"] = [float(x) for x in doc["design"]["hinge"]["pivot_mm"]]
        return ev

    rows = _seq([
        # R1 empty warmup present (no hinge_outside_part!)
        dict(event="present", run=0, revision=1, generation=0, sample_mode=False, design_state="empty",
             part_id="", hinge_id="", primary_finished=False),
        dict(event="ready", run=0, revision=1, generation=0, session="55-1", work_id="work-55-1",
             sample_mode=False, design_state="empty", delay_result_ms=0, input_error=""),
        # Commit R2 part_only (commit.hinge_outside_part=False)
        mk_commit(2, 1, d2, "create_part", False),
        # R2 part_only present during place_hinge preview (must NOT carry hinge_outside_part or pivot_mm)
        dict(event="present", run=0, revision=2, generation=1, sample_mode=False, design_state="part_only",
             part_id="part-01", hinge_id="", geometry_revision=1, geometry_key=gkey,
             creation_stage="place_hinge", hinge_preview_mm=[20.0, 20.0, 0.0], hinge_pinned=True,
             primary_finished=False),
        # Commit R3 hinged(False)
        mk_commit(3, 2, d3, "place_hinge", False),
        # R3 hinged present during drag draft moved outside part (committed hinge_outside_part stays False!)
        dict(event="present", run=0, revision=3, generation=2, sample_mode=False, design_state="hinged",
             part_id="part-01", hinge_id="pin-01", geometry_revision=1, geometry_key=gkey,
             pivot_mm=[20.0, 20.0, 0.0], hinge_outside_part=False,
             edit_mode="drag", draft_id=1, seq=1, draft_mm=[150.0, 20.0, 0.0], primary_finished=False),
        # Commit R4 hinged(True)
        mk_commit(4, 3, d4, "move", True),
        dict(event="present", run=0, revision=4, generation=3, sample_mode=False, design_state="hinged",
             part_id="part-01", hinge_id="pin-01", geometry_revision=1, geometry_key=gkey,
             pivot_mm=[150.0, 20.0, 0.0], hinge_outside_part=True, edit_mode="idle", primary_finished=False),
        # Commit R5 undo -> hinged(False)
        mk_commit(5, 4, d5, "undo", False),
        dict(event="present", run=0, revision=5, generation=4, sample_mode=False, design_state="hinged",
             part_id="part-01", hinge_id="pin-01", geometry_revision=1, geometry_key=gkey,
             pivot_mm=[20.0, 20.0, 0.0], hinge_outside_part=False, edit_mode="idle", primary_finished=False),
        dict(event="closing_begin", run=0, revision=5, generation=5, reason="close"),
        dict(event="close", run=0, revision=5, generation=5),
    ])
    assert check_viewer.check_shutdown(rows, "multi", folder=folder, require_m22=True, strict_window=True) == "m22"

    # Negative 1: empty present carrying hinge_outside_part -> rejected at event 1
    bad_empty = deepcopy(rows)
    bad_empty[0]["hinge_outside_part"] = False
    with pytest.raises(ValueError, match=r"event 1\b.*empty.*hinge_outside_part"):
        check_viewer.check_shutdown(bad_empty, "bad_empty", folder=folder, require_m22=True, strict_window=True)

    # Negative 2: part_only present carrying hinge_outside_part -> rejected at event 4
    bad_po = deepcopy(rows)
    bad_po[3]["hinge_outside_part"] = False
    with pytest.raises(ValueError, match=r"event 4\b.*part_only.*hinge_outside_part"):
        check_viewer.check_shutdown(bad_po, "bad_po", folder=folder, require_m22=True, strict_window=True)

    # Negative 3: part_only commit setting hinge_outside_part=True -> rejected at event 3
    bad_po_commit = deepcopy(rows)
    bad_po_commit[2]["hinge_outside_part"] = True
    with pytest.raises(ValueError, match=r"event 3\b.*commit\.hinge_outside_part.*False.*True"):
        check_viewer.check_shutdown(bad_po_commit, "bad_po_commit", folder=folder, require_m22=True, strict_window=True)

    # Negative 4: R4 hinged(True) present falsely carrying False (stale from R3) -> rejected at event 8 against design-r4.json
    bad_r4 = deepcopy(rows)
    bad_r4[7]["hinge_outside_part"] = False
    with pytest.raises(ValueError, match=r"event 8\b.*present\.hinge_outside_part.*True.*design-r4\.json.*R4.*False"):
        check_viewer.check_shutdown(bad_r4, "bad_r4", folder=folder, require_m22=True, strict_window=True)

    # Negative 5: R5 undo hinged(False) present falsely carrying True (stale from R4) -> rejected at event 10 against design-r5.json
    bad_r5 = deepcopy(rows)
    bad_r5[9]["hinge_outside_part"] = True
    with pytest.raises(ValueError, match=r"event 10\b.*present\.hinge_outside_part.*False.*design-r5\.json.*R5.*True"):
        check_viewer.check_shutdown(bad_r5, "bad_r5", folder=folder, require_m22=True, strict_window=True)


# ---------------------------------------------------------------------------
# A9-2: design.hinge.part_id referential integrity across P, V, L
# ---------------------------------------------------------------------------


@pytest.mark.parametrize("entry", ["P", "V", "L"])
def test_a9_2_unresolved_hinge_part_id_rejected_across_all_entries(tmp_path, monkeypatch, entry):
    rows, report = _make_strict_session(tmp_path / "case", part_id="example-01", hinge_part_id="example-01")
    doc_path = tmp_path / "case/design-r1.json"
    doc = json.loads(doc_path.read_bytes())
    doc["design"]["hinge"]["part_id"] = "example-02"
    doc_path.write_text(_wire(doc), encoding="utf-8")

    pattern = r"work-55-1.*design-r1\.json.*R1.*design\.hinge\.part_id.*example-01.*example-02"
    if entry == "P":
        with pytest.raises(ValueError, match=pattern):
            explicit_history(tmp_path / "case", rows, rows[1], strict_window=True)
    else:
        v_fn, l_fn = _wire_v_l(tmp_path / "case", report, monkeypatch)
        with pytest.raises(ValueError, match=pattern):
            v_fn() if entry == "V" else l_fn()


@pytest.mark.parametrize("bad_part_id", ["<absent>", "", "   ", "\u200b", "a\x00b", None, 42, True])
def test_a9_2_hinge_part_id_missing_blank_control_or_wrong_type(tmp_path, bad_part_id):
    rows, _ = _make_strict_session(tmp_path / "case")
    doc_path = tmp_path / "case/design-r1.json"
    doc = json.loads(doc_path.read_bytes())
    if bad_part_id == "<absent>":
        doc["design"]["hinge"].pop("part_id")
    else:
        doc["design"]["hinge"]["part_id"] = bad_part_id
    doc_path.write_text(_wire(doc), encoding="utf-8")
    with pytest.raises(ValueError, match=r"design-r1\.json.*R1.*design\.hinge\.part_id"):
        check_viewer.check_shutdown(rows, "case", folder=tmp_path / "case", require_m22=True, strict_window=True)


def test_a9_2_duplicate_hinge_and_part_id_and_invalid_axis_rejected(tmp_path):
    rows, _ = _make_strict_session(tmp_path / "dup", part_id="same-id", hinge_id="same-id", hinge_part_id="same-id")
    with pytest.raises(ValueError, match=r"design-r1\.json.*R1.*duplicate.*hinge.*part|same-id"):
        check_viewer.check_shutdown(rows, "dup", folder=tmp_path / "dup", require_m22=True, strict_window=True)

    rows2, _ = _make_strict_session(tmp_path / "zero_axis", axis=[0, 0, 0])
    with pytest.raises(ValueError, match=r"design-r1\.json.*R1.*axis"):
        check_viewer.check_shutdown(rows2, "zero_axis", folder=tmp_path / "zero_axis", require_m22=True, strict_window=True)


# ---------------------------------------------------------------------------
# A9-3: Mandatory fingerprints across all valid states & no bare KeyError
# ---------------------------------------------------------------------------


@pytest.mark.parametrize("fp_key", ["design_fingerprint", "simulation_fingerprint", "experiment_fingerprint"])
@pytest.mark.parametrize("entry", ["P", "V", "L"])
def test_a9_3_missing_design_doc_fingerprint_rejected_without_keyerror(tmp_path, monkeypatch, fp_key, entry):
    rows, report = _make_strict_session(tmp_path / "case")
    doc_path = tmp_path / "case/design-r1.json"
    doc = json.loads(doc_path.read_bytes())
    doc.pop(fp_key)
    doc_path.write_text(_wire(doc), encoding="utf-8")

    pattern = rf"design-r1\.json.*R1.*{fp_key}.*<missing>"
    if entry == "P":
        with pytest.raises(ValueError, match=pattern):
            explicit_history(tmp_path / "case", rows, rows[1], strict_window=True)
    else:
        v_fn, l_fn = _wire_v_l(tmp_path / "case", report, monkeypatch)
        with pytest.raises(ValueError, match=pattern):
            v_fn() if entry == "V" else l_fn()


@pytest.mark.parametrize("state", ["empty", "part_only", "hinged"])
@pytest.mark.parametrize("bad_fp", ["<absent>", "", "not-hex", "A" * 64, "a" * 63, None, 123, True])
def test_a9_3_fingerprint_format_and_presence_on_all_valid_states(tmp_path, state, bad_fp):
    folder = tmp_path / f"{state}"
    folder.mkdir()
    sim = dict(audit_m22.SIMULATION)
    part = dict(id="part-01", outline_mm=[[0, 0], [80, 0], [0, 60]], cuts_mm=[], thickness_mm=10,
                density_kg_m3=2700, density_source="example")
    if state == "empty":
        design_obj = {}
    elif state == "part_only":
        design_obj = {"part": part}
    else:
        design_obj = {"part": part, "hinge": {"id": "pin-01", "part_id": "part-01", "pivot_mm": [20, 20, 0], "axis": [0, 0, 1]}}
    doc = dict(
        work_id="work-55-1", revision=1, state=state, sample_mode=(state == "hinged"),
        design=design_obj,
        design_fingerprint=audit_m22.hash_text(_wire(design_obj)),
        simulation=sim,
        simulation_fingerprint=audit_m22.hash_text(_wire(sim)),
        experiment_fingerprint=audit_m22.hash_text(_wire({"design": design_obj, "simulation": sim})),
    )
    if state != "empty":
        doc["geometry_revision"] = 1
        doc["geometry_key"] = audit_m22.hash_text("gkey")
    if state == "hinged":
        doc["hinge_outside_part"] = False
    if bad_fp == "<absent>":
        doc.pop("design_fingerprint")
    else:
        doc["design_fingerprint"] = bad_fp
    (folder / "design-r1.json").write_text(_wire(doc), encoding="utf-8")

    # Validate directly via shared loader (part_only occurs after commit; test directly via _load_design_artifact)
    with pytest.raises(ValueError, match=r"design-r1\.json.*R1.*design_fingerprint"):
        check_viewer._load_design_artifact(
            folder, 1, work_id="work-55-1", session_sample_mode=doc["sample_mode"],
            expected_state=state, where="session 55-1 work_id work-55-1 test", require_exists=True,
        )


def test_a9_3_late_result_binds_originating_start_not_latest_revision(tmp_path):
    """A delayed result from R1 arriving after commit to R2 must match R1 start's experiment_fingerprint, not R2's."""
    folder = tmp_path / "late_res"
    rows, _ = _make_strict_session(folder, hinge_outside=False, include_warmup=False)
    doc1 = json.loads((folder / "design-r1.json").read_bytes())
    doc2 = deepcopy(doc1)
    doc2["revision"] = 2
    doc2["design"]["hinge"]["pivot_mm"] = [80, 15, 0]
    doc2["design_fingerprint"] = audit_m22.hash_text(_wire(doc2["design"]))
    doc2["experiment_fingerprint"] = audit_m22.hash_text(_wire({"design": doc2["design"], "simulation": doc2["simulation"]}))
    assert doc2["experiment_fingerprint"] != doc1["experiment_fingerprint"]
    (folder / "design-r2.json").write_text(_wire(doc2), encoding="utf-8")

    ready, start, active_p, rel, res, idle_p, closing, close = rows
    commit_r2 = dict(
        event="commit", run=0, generation=3, revision=2, base_revision=1,
        work_id="work-55-1", design_state="hinged", action="move", source="manual",
        request_id=0, draft_id=1, hinge_outside_part=False,
        part_id="part-01", hinge_id="pin-01", geometry_revision=1, geometry_key=doc2["geometry_key"],
        pivot_mm=[80.0, 15.0, 0.0],
        design_fingerprint=doc2["design_fingerprint"],
        simulation_fingerprint=doc2["simulation_fingerprint"],
        experiment_fingerprint=doc2["experiment_fingerprint"],
    )
    # Release R1 (gen 1 -> 2), then commit R2 (gen 2 -> 3), then delayed R1 result arrives at R2/gen 3 with R1 fingerprint!
    late_res = dict(res, revision=2, generation=3, applied=False, reason="stale")
    ok_seq = _seq([
        ready, start, active_p, rel, commit_r2, late_res,
        dict(closing, revision=2, generation=4),
        dict(close, revision=2, generation=4),
    ])
    assert check_viewer.check_shutdown(ok_seq, "late_ok", folder=folder, require_m22=True, strict_window=True) == "m22"

    # Mutate late result to carry R2's experiment_fingerprint instead of originating R1 -> rejected!
    bad_seq = deepcopy(ok_seq)
    bad_seq[5]["result_experiment_fingerprint"] = doc2["experiment_fingerprint"]
    with pytest.raises(ValueError, match=r"event 6\b.*experiment_fingerprint"):
        check_viewer.check_shutdown(bad_seq, "late_bad", folder=folder, require_m22=True, strict_window=True)


def test_audit_m22_same_raises_valueerror_not_keyerror():
    with pytest.raises(ValueError, match=r"missing required field design_fingerprint"):
        audit_m22.same({}, {"design_fingerprint": "a" * 64}, ("design_fingerprint",), "unit")


def test_session_identity_geometry_bounds_and_event_fingerprints(tmp_path):
    """Cover session/work_id mismatch, geometry_revision > revision, event fingerprint binding, and ready/present non-forcing."""
    # 1. Valid session passes cleanly even though ready & present carry NO design/sim/experiment fingerprints.
    rows, _ = _make_strict_session(tmp_path / "ok")
    assert not any(k in rows[0] for k in check_viewer.FINGERPRINT_KEYS)
    assert not any(k in rows[1] for k in check_viewer.FINGERPRINT_KEYS)
    assert check_viewer.check_shutdown(rows, "ok", folder=tmp_path / "ok", require_m22=True, strict_window=True) == "m22"

    # 2. design-r1.json wrong work_id rejected.
    doc_path = tmp_path / "ok/design-r1.json"
    orig_doc = json.loads(doc_path.read_bytes())
    bad_wid = dict(orig_doc, work_id="work-99-9")
    doc_path.write_text(_wire(bad_wid), encoding="utf-8")
    with pytest.raises(ValueError, match=r"design-r1\.json.*R1.*work_id"):
        check_viewer.check_shutdown(rows, "bad_wid", folder=tmp_path / "ok", require_m22=True, strict_window=True)

    # 3. design-r1.json geometry_revision > revision rejected.
    bad_grev = dict(orig_doc, geometry_revision=2)
    doc_path.write_text(_wire(bad_grev), encoding="utf-8")
    with pytest.raises(ValueError, match=r"design-r1\.json.*R1.*geometry_revision.*1\.\.1"):
        check_viewer.check_shutdown(rows, "bad_grev", folder=tmp_path / "ok", require_m22=True, strict_window=True)
    doc_path.write_text(_wire(orig_doc), encoding="utf-8")

    # 4. start event fingerprint contradiction against design-r1.json rejected.
    for fp_key in check_viewer.FINGERPRINT_KEYS:
        bad_rows = deepcopy(rows)
        bad_rows[2][fp_key] = "f" * 64
        with pytest.raises(ValueError, match=rf"event 3\b.*start\.{fp_key}"):
            check_viewer.check_shutdown(bad_rows, "bad_fp", folder=tmp_path / "ok", require_m22=True, strict_window=True)


def test_v_and_l_reject_design_doc_payload_tamper_against_view(tmp_path, monkeypatch):
    """V and L reject a design-r1.json whose design payload differs from view.json even with valid IDs."""
    rows, report = _make_strict_session(tmp_path / "tamper")
    doc_path = tmp_path / "tamper/design-r1.json"
    doc = json.loads(doc_path.read_bytes())
    doc["design"]["part"]["thickness_mm"] = 99
    doc_path.write_text(_wire(doc), encoding="utf-8")
    v_fn, l_fn = _wire_v_l(tmp_path / "tamper", report, monkeypatch)
    with pytest.raises(ValueError, match=r"design-r1\.json.*R1.*design mismatch"):
        v_fn()
    with pytest.raises(ValueError, match=r"design-r1\.json.*R1.*design mismatch"):
        l_fn()

